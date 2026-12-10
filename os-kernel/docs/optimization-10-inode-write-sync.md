# 内核优化记录 10：inode 写入元数据同步合并

日期：2026-11-29。基线：提交 `41742e9` 的 `src/fs/inode.c`；优化：当前工作树。所有编译和测试均在 WSL2 Ubuntu 24.04 原生目录 `/root/OS_LAB-inode-index-work` 中完成，QEMU raw 镜像保持串行访问。

## 问题

原 `inode_map()` 在写入过程中每次分配直接数据块或首次分配间接块时，立即调用 `inode_sync()`；填充间接块项时则立即同步间接块。随后 `inode_write()` 又为文件大小增长同步一次 inode。一次跨多个块的新建或追加写入因此反复获取同一 inode 表块、复制相同或逐步变化的 `InodeEntry`，并重复进入缓存事务快照路径。

这些重复同步不增加最终持久化信息，也不改变设备读写次数，但会放大缓存获取、睡眠锁、内存复制和事务记录开销。问题在直接块到间接块边界处尤其明显：数据映射、间接指针和文件大小最终属于同一个原子操作，却在中途被多次发布到缓存快照。

## 设计

`inode_map()` 仍负责分配数据块、间接块并更新内存中的映射，但不再立即同步 inode 元数据；它通过 `modified` 输出参数报告本次映射是否发生变化。`inode_write()` 在循环中累积 `metadata_modified`，写完所有数据块后更新 `entry->num_bytes`，若映射或大小发生变化，只在返回前执行一次 `inode_sync(ctx, inode, true)`。

数据块、间接块、inode 表块和 bitmap 仍由同一个 `OpContext` 管理，提交边界、WAL 顺序、checkpoint、恢复协议、磁盘格式、inode 锁和分配顺序均未改变。相同大小覆盖已有映射时 `metadata_modified` 保持为 false，因此完全跳过 inode 元数据同步。

## 不变量

- `inode_write()` 返回前，所有新建映射和最终文件大小都已经同步到同一缓存事务；调用者提交前，磁盘 inode 表块仍保持旧值。
- 直接块、间接指针和间接块项的变化都通过 `modified` 汇总，不会因跨块写入遗漏元数据发布。
- `inode_map(NULL, ...)` 的只读路径不会分配或修改映射；读取语义不变。
- 每次写入最多新增一次 inode 表块同步；相同大小覆盖为零次。
- 没有合并或拆分调用者的事务，没有减少数据块和间接块的事务记录，也没有改变 `OP_MAX_NUM_BLOCKS` 限制。

## 正确性验证

官方 `src/fs/test/inode_test.cpp` 和 `cache_test.cpp` 保持未修改。新增独立测试 `src/fs/bench/inode_write_test.cpp`，通过全局缓存包装器统计 acquire、release、sync 和 inode 表块 sync 次数：

- 一次事务写入 8 个数据块，提交前检查磁盘 inode 大小仍为旧值，提交后要求恰好一次 inode 元数据同步、8 个数据块快照加 1 个 inode 快照，并完整读回校验。
- 预分配 12 个直接块后追加 4 个块，覆盖首次间接块分配，要求恰好一次 inode 元数据同步，检查间接指针和大小提交，并完整读回。
- 对已存在映射执行相同大小覆盖，要求零次 inode 元数据同步。

最终实现连续运行 20 次均为 `inode_write_test: OK`，汇总 `runs=20 failures=0`，见 [重复测试日志](logs/inode-write-repeat.log)。严格 `-fsanitize=undefined -fno-sanitize-recover=all` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下，独立测试、写入基准、官方 inode 八项、官方缓存 23 项和 22 点掉电注入全部通过，见 [UBSan 日志](logs/inode-write-ubsan.log)。

最终完整串行门禁返回 0：Lab1 三次通过，Lab2、Lab3、官方与独立文件系统测试通过，干净重建后 Final 四项标记全部为 `OK`，见 [完整门禁日志](logs/inode-write-full-gate.log)。门禁同时刷新 [独立测试](logs/inode-write-test.log) 和 [三轮基准](logs/inode-write-results.log)。

## 性能实验

新增 `src/fs/bench/inode_write_bench.cpp`，复用官方 Mock 块设备，不修改官方测试。三类工作负载均为 1,000 次操作：

- `write_new_4k`：新建并写入 4 KiB，共 8 个数据块。
- `write_append_3k5`：已有 12 个直接块，追加 3,584 字节并首次分配间接块。该大小使数据、间接块、bitmap 和 inode 共占用 10 个事务块，遵守 `OP_MAX_NUM_BLOCKS`。
- `write_overwrite_4k`：对已有 4 KiB 文件执行相同大小覆盖，作为未改变路径的对照。

基线二进制由 `41742e9` 的 `inode.c` 构建，优化二进制由当前实现构建；两者使用相同基准源码和编译选项，在原生 WSL 文件系统交替运行五轮，偶数轮反转顺序。五轮中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 新建 4 KiB | 11.039 μs/op | 8.963 μs/op | 降低 18.81% |
| 间接块边界追加 3.5 KiB | 13.139 μs/op | 10.934 μs/op | 降低 16.78% |
| 相同大小覆盖 4 KiB | 5.839 μs/op | 5.340 μs/op | 降低 8.55%，不单独宣称收益 |

确定性操作次数变化如下，均为 1,000 次操作累计值：

| 工作负载 | acquire/sync 总数 | inode 元数据 sync | 设备 reads/writes |
|---|---:|---:|---:|
| 新建 4 KiB | 25,000 → 9,000 | 17,000 → 1,000 | 9/22,000 → 9/22,000 |
| 间接块边界追加 | 23,000 → 15,000 | 9,000 → 1,000 | 7,001/22,000 → 7,001/22,000 |
| 相同大小覆盖 | 8,000 → 8,000 | 0 → 0 | 0/18,000 → 0/18,000 |

相同大小覆盖的操作计数完全不变，其 8.55% 时间差应视为主机噪声或代码布局效应，不作为优化收益。新建和追加路径的改善则同时体现在中位耗时和确定的 inode 同步次数下降上。原始五轮数据见 [A/B 日志](logs/inode-write-ab.log)。结论是 Mock 文件系统微基准，不等同于 QEMU 端到端磁盘带宽。

## 边界

本优化只消除同一 inode 写入过程中的重复元数据同步，不改变 inode 锁、事务最大块数或日志协议。单次写入若本身超过事务容量，仍应按调用方分块提交；本轮没有扩大 `OP_MAX_NUM_BLOCKS`。跨块写入的最终映射和大小在同一事务发布，但中途异常仍遵循原有未提交事务语义，不承诺已写入数据在事务提交前可见。
