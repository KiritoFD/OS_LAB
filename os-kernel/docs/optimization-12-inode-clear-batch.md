# 优化 12：inode 清理按 bitmap 块批量释放

日期：2026-11-30。基线为优化前工作树（提交 `d0e2bfd`）复制的独立 WSL 原生目录 `/root/OS_LAB-inode-clear-baseline`；优化、构建和测试在 `/root/OS_LAB-inode-index-work` 完成。所有 QEMU raw 镜像访问保持串行。

## 问题与根因

原 `inode_clear()` 对每个直接数据块、间接数据块和间接块本身分别调用 `cache->free()`。`cache_free()` 每次都会获取对应 bitmap 块、清除一个 bit、同步缓存快照并释放。一个最大 inode 包含 12 个直接数据块、128 个间接数据块和 1 个间接块，共 141 个块；当它们位于同一 bitmap 块时，原路径需要 141 次 bitmap acquire/release、141 次快照同步和 141 次 512 字节快照复制。

这些块属于同一次清理事务，没有必要为每个 bit 重复经历缓存所有权和快照路径。事务日志原本就会按不同 bitmap 块合并提交，因此主要浪费发生在缓存层，而不是设备写次数。

## 设计与不变量

`BlockCache` 新增 `free_many(ctx, block_nos, count)`，见 `src/fs/cache.h:251-267`。`cache_free_many()` 在 `src/fs/cache.c:625-682` 中按 bitmap 块分组：每个有效 bitmap 块只获取一次，块内清除所有请求 bit，确有变化时只同步一次，然后释放；全部分组完成后统一降低分配提示。固定大小嵌套扫描的上界由调用方保证为 `INODE_MAX_BLOCKS + 1 = 141`，不需要在内核中额外分配排序缓冲。

`inode_clear()` 在 `src/fs/inode.c:220-251` 先把直接块、间接数据块和间接块本身收集到栈数组，再一次提交给 `free_many()`，最后清零 inode 元数据并同步一次。

- 无效块号忽略；重复块号和已经空闲的块不重复清除，但仍与 `free()` 一样可以降低分配提示。
- 分配提示仍只降不升，完整回绕扫描继续保证正确性。
- 任意时刻最多持有一个 bitmap 块缓存；先释放间接块缓存，再获取 bitmap，锁序未增加新的嵌套层级。
- 全部 bitmap 修改和 inode 元数据仍属于调用者的同一个 `OpContext`；`ctx == NULL` 保留立即写语义。
- WAL、checkpoint、恢复协议、磁盘格式、inode 锁和事务容量均未改变。

## 正确性验证

新增 `src/fs/bench/inode_clear_test.cpp`，官方 `src/fs/test/inode_test.cpp` 和 `cache_test.cpp` 保持未修改。覆盖最大 141 块事务清理、重复块号与非法块号、重复清理幂等性、2 块和最大文件立即清理、跨两个 bitmap 块立即清理，以及清理后分配提示降低到最小被释放块。

关键操作计数：最大文件事务清理只调用一次 `free_many()`，inode 层 acquire/release 为 2/2（间接块与 inode 表块各一次），inode 元数据同步一次；重复清理不调用 `free_many()`，只同步 inode 元数据。立即写测试直接检查模拟设备写次数：2 块文件从基线的 3 次降为 2 次，最大文件为 2 次（1 次 bitmap + 1 次 inode），跨两个 bitmap 块为 3 次。

最终实现在 `-fsanitize=undefined -fno-sanitize-recover=all` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下连续运行 20 次，汇总 `runs=20 failures=0`，见 [重复日志](logs/inode-clear-repeat.log)。同一严格配置下，独立测试、清理基准、官方缓存 23 项、官方 inode 八项和 22 点掉电注入全部通过，见 [UBSan 日志](logs/inode-clear-ubsan.log)。

## 性能实验

新增 `src/fs/bench/inode_clear_bench.cpp`，三类负载各 500 次操作。每轮在计时外重新写回文件，计时仅包含 `begin_op + inodes.clear + end_op`。`scripts/inode_clear_ab.sh` 交替运行基线与优化二进制五轮，偶数轮反转顺序；最终取中位数。

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 单块文件 | 2.148 μs/op | 2.130 μs/op | 降低 0.84%，基本持平 |
| 12 个直接块 | 4.099 μs/op | 2.174 μs/op | 降低 46.96%，约 1.89 倍 |
| 最大 140 数据块 + 间接块 | 26.068 μs/op | 3.198 μs/op | 降低 87.73%，约 8.15 倍 |

12 块负载的 `free()` 调用从每操作 12 次降为一次 `free_many()`；最大文件从 141 次降为一次。事务基准中的模拟设备读写次数不变，因为原实现已经按不同 bitmap 块提交；收益来自重复缓存获取、释放和快照复制减少。单块对照处于噪声范围，不宣称其独立显著提速。原始数据见 [五轮 A/B 日志](logs/inode-clear-ab.log)，三轮门禁结果见 [结果日志](logs/inode-clear-results.log)。

## 门禁与边界

`docs/tools/verify_all.sh` 已构建并执行 `inode_clear_test`，连续运行三轮 `inode_clear_bench`，并检查测试与三个基准标记。最终完整串行门禁返回 0：Lab1 三次通过，Lab2、Lab3、官方与独立文件系统测试通过，干净重建后 Final 四项均为 `OK`，见 [完整门禁日志](logs/inode-clear-full-gate.log)。

本优化针对单个 inode 清理，不改变跨 inode 删除的全局事务策略，也不声称降低最终设备写次数。嵌套分组扫描在 141 项上界内保持常数级实现；若未来引入更大批量释放，应重新评估分组数据结构和栈数组上界。
