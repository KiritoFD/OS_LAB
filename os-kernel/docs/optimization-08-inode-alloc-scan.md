# 内核优化记录 08：inode 表块分组分配扫描

日期：2026-11-29。基线：提交 `35e996d` 的 `src/fs/inode.c`；优化：当前工作树。编译、测试和 QEMU 均在 WSL2 原生目录 `/root/OS_LAB-inode-scan-baseline` 与 `/root/OS_LAB-inode-index-work` 中执行，raw 镜像保持串行访问。

## 问题

滚动提示消除了已占用前缀的重复扫描，但 `inode_alloc()` 仍为每个候选 inode 调用一次 `cache->acquire()` 和 `cache->release()`。同一 inode 表块最多容纳 `INODE_PER_BLOCK` 个连续候选，因此高占用表的一次长扫描会对同一缓存块反复获取睡眠锁、更新 LRU 并执行哈希查找。

本轮优化扫描的缓存所有权粒度，不改变 inode 格式、分配顺序、滚动提示或回收协议。官方 `src/fs/test/inode_test.cpp` 与 `cache_test.cpp` 保持未修改。

## 设计

扫描仍从 `alloc_hint` 开始，并在 `num_inodes - 1` 个可分配项上完整回绕。外层循环每次确定当前候选所在的 inode 表块并获取一次缓存；内层循环连续检查该块内的候选，直到发现空项或到达块边界。发现空项时，在同一块锁内清零、写入类型、提交事务快照并释放缓存，然后发布提示并返回。

跨块时先释放旧块，再获取下一块，因此任意时刻只持有一个 inode 表块的缓存锁，锁顺序与原先逐项扫描一致。块内候选变多只会把既有睡眠锁的持有时间限制在最多 `INODE_PER_BLOCK` 次内存检查内，不会跨越设备 I/O 或事务提交。`alloc_hint` 的 CAS 规则不变：并发释放或分配使提示过期时，仍由完整回绕扫描保证正确性。

## 正确性验证

扩展独立测试 `src/fs/bench/inode_alloc_test.cpp`，新增表块边界用例：在两张完整表块和最后一张部分表块中，依次释放每块首尾槽、下一块首槽和最后一项，验证分配顺序与回绕前序列完全一致。原有非连续集合精确复用、inode 清零和四线程并发测试继续执行。

最终实现连续运行 20 次，结果均为 `run=N PASS`，汇总 `runs=20 failures=0`，见 [并发重复日志](logs/inode-alloc-scan-repeat.log)。官方 `inode_test` 八项和 `cache_test` 23/23 通过。严格 `-fsanitize=undefined -fno-sanitize-recover=all` 构建下，独立分配测试、官方 inode 测试、官方缓存测试和分配基准均返回 0，见 [UBSan 日志](logs/inode-alloc-scan-ubsan.log)。最终[完整串行门禁](logs/inode-alloc-scan-full-gate.log)返回 0，Lab1 三次、Lab2、Lab3、全部官方与独立文件系统测试以及干净重建后的 Final 四项标记均通过。

## 性能实验

复用 `src/fs/bench/inode_alloc_bench.cpp` 的 1024 项 inode 表，测量顺序分配、尾部释放复用和高占用表精确复用。基线与优化版使用相同编译选项，在原生 WSL 文件系统交替运行五轮，偶数轮反转顺序；复现入口为 `scripts/inode_alloc_scan_ab.sh BASELINE_ROOT OPTIMIZED_ROOT`。

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 顺序分配 1022 个 inode | 1.493 μs/op | 1.543 μs/op | 增加 3.35% |
| 尾部释放复用 | 5.702 μs/op | 5.647 μs/op | 降低 0.96% |
| 高占用表精确复用 | 56.436 μs/op | 17.462 μs/op | 降低 69.06% |

原始记录见 [五轮 A/B 日志](logs/inode-alloc-scan-ab.log)。三类工作负载的设备读写次数均不变。顺序分配每次只找到一个空项，却增加了块边界判断，因此本轮回退 3.35%，不宣称全面提速；尾部复用差异很小，处于单次分配加事务提交的噪声范围。高占用扫描是主要收益场景：同一表块内大量已占用槽不再重复获取缓存。

优化版第 2 轮高占用扫描为 67.772 μs/op，慢于该轮基线 59.764 μs/op，其余四轮均明显快于基线。该 outlier 保留在原始日志中，性能结论以五轮中位数和确定的缓存获取次数减少为依据，不宣称逐轮稳定提速。

## 边界

固定 inode 表块是天然扫描分组，不增加新的全局锁或每桶锁。块内提前返回仍先释放缓存再发布提示；无空项时逐块释放，最终保持原有 `PANIC` 行为。磁盘格式、WAL、checkpoint、崩溃恢复和 inode 哈希索引均未改变。
