# 优化 13：单次 inode I/O 保留间接块映射

日期：2026-11-30。基线为提交 `2c41838` 的优化前状态，复制到独立 WSL 原生目录 `/root/OS_LAB-inode-map-baseline`；优化、构建和测试在 `/root/OS_LAB-inode-index-work` 完成。所有 QEMU raw 镜像访问保持串行。

## 问题与根因

原 `inode_map()` 每映射一个间接数据块都会获取并释放同一个 inode 间接块。`inode_read()` 和 `inode_write()` 随后再获取数据块，导致一次跨 128 个间接数据块的读取或写入重复经历 128 次间接块缓存所有权交接。每次交接都包含缓存查找、引用计数更新和睡眠锁操作，但映射内容在单次 inode I/O 期间不会变化。

该重复开销位于缓存层，不是设备传输本身。优化目标是减少映射锁往返，同时保持稀疏洞、EOF、事务和锁顺序语义。

## 设计与不变量

`inode_map()` 在 `src/fs/inode.c:297-370` 增加可选 `Block **retained_indirect` 参数。调用方传入非空指针时，首次映射间接块后把所有权保留到该次 read/write 结束；后续数据块复用同一指针。传入 `NULL` 时保持原先的一次性获取/释放行为，目录扫描继续使用该路径。

`inode_read()` 在 `src/fs/inode.c:373-399` 维护一个间接块指针，正常结束、EOF 和稀疏洞都统一释放。`inode_write()` 在 `src/fs/inode.c:402-449` 维护同样所有权，在同步 inode 元数据前释放间接块，避免改变原有的间接块到 inode 表块锁序；异常路径也释放已保留指针。

- inode 锁仍覆盖整个读写调用，间接块内容不会被并发修改。
- 嵌套顺序仍为 inode 锁、间接块、数据块；跨块时不增加新的锁层级。
- 数据块、首次分配的间接块、bitmap 和 inode 元数据仍属于同一个 `OpContext`。
- 稀疏洞读取仍在洞前停止，零长度和 EOF 读取不获取任何块。
- WAL、checkpoint、恢复协议、磁盘格式和 `ctx == NULL` 立即写语义均未改变。
- 官方 `src/fs/test/inode_test.cpp` 与 `cache_test.cpp` 未修改。

## 正确性验证

新增 `src/fs/bench/inode_map_test.cpp`，覆盖 12 个直接块读取、单个间接块读取、128 个间接数据块读取、完整 140 块读取、非对齐直接/间接边界读取、8 块覆盖写、12 个直接块后首次追加间接块、稀疏洞、EOF、零长度读取，以及两个独立 inode 的并发覆盖写和完整读取。

关键操作计数：128 个间接数据块读取为 129 次 acquire/release，其中间接块只获取 1 次、同步 0 次；8 块间接覆盖写为 9 次 acquire/release，其中间接块只获取 1 次、数据块同步 8 次；首次间接追加为 3 次 acquire/release，数据块、间接块和 inode 各同步一次。所有路径 acquire/release 平衡。

最终实现使用 `-fsanitize=undefined -fno-sanitize-recover=all` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 连续运行 20 次，汇总 `runs=20 failures=0`，见 [重复日志](logs/inode-map-repeat.log)。同一严格配置下，独立测试、映射基准、官方缓存 23 项、官方 inode 八项和 22 点掉电注入全部通过，见 [UBSan 日志](logs/inode-map-ubsan.log)。

## 性能实验

新增 `src/fs/bench/inode_map_bench.cpp`。读取基准分别执行 1,000 次直接块、1,000 次单间接块、500 次 128 间接块和 500 次完整文件读取，每次校验完整内容；写基准执行 1,000 次 8 块间接覆盖写，计时包含 `begin_op + inodes.write + end_op`。`scripts/inode_map_ab.sh` 交替运行基线与优化二进制五轮，偶数轮反转顺序，最终取中位数。

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 12 个直接块读取 | 1.708 μs/op | 1.700 μs/op | 降低 0.47%，基本持平 |
| 单间接块读取 | 0.284 μs/op | 0.294 μs/op | 增加 3.52%，绝对差 0.010 μs/op |
| 128 个间接块读取 | 71.660 μs/op | 53.291 μs/op | 降低 25.63%，约 1.34 倍 |
| 完整 140 块读取 | 76.096 μs/op | 59.200 μs/op | 降低 22.20%，约 1.29 倍 |
| 8 块间接覆盖写 | 7.912 μs/op | 7.171 μs/op | 降低 9.37%，约 1.10 倍 |

128 间接块读取的间接块 acquire 从每操作 128 次降为 1 次，总 acquire/release 从 256 次降为 129 次；8 块覆盖写从 8 次降为 1 次，总 acquire/release 从 16 次降为 9 次。数据块同步次数不变。

设备读写次数基本不变，但完整 140 块读取从 70,000 次设备读增至 70,500 次，即每操作增加 1 次读，写次数仍为 0。原因是读取期间长期保留间接块缓存，占用一个缓存槽并改变完整文件顺序读取的淘汰行为；该项缓存代价明确保留，不声称设备 I/O 下降。单间接块对照的 3.52% 回退处于小额绝对差和主机噪声范围，不宣称该模式提速。原始数据见 [五轮 A/B 日志](logs/inode-map-ab.log)，独立单轮结果见 [基线日志](logs/inode-map-baseline-bench.log) 与 [优化日志](logs/inode-map-optimized-bench.log)。

## 门禁与边界

`docs/tools/verify_all.sh` 已纳入 `inode_map_test` 和连续三轮 `inode_map_bench`，并检查独立测试与五个基准标记。完整串行门禁返回 0，日志见 [完整门禁](logs/inode-map-full-gate.log)；三轮门禁基准见 [门禁基准](logs/inode-map-results.log)，独立测试见 [映射正确性测试](logs/inode-map-test.log)。

本优化只覆盖单次 inode read/write 的间接块复用，不改变跨 inode 的全局事务策略。间接块所有权的保留会延长缓存占用时间；完整文件顺序读取增加一次设备读的取舍已量化。若未来改变缓存容量、替换策略或引入多层间接块，应重新评估该取舍。
