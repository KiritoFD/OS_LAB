# 内核优化记录 07：内存 inode 哈希索引

日期：2026-11-29。基线：提交 `4a50e9b` 的 `src/fs/inode.c` 与 `src/fs/inode.h`；优化：当前工作树。所有编译、QEMU 和测试均在 WSL2 原生目录 `/root/OS_LAB-inode-index-work` 与对应基线目录中完成，QEMU raw 镜像保持串行访问。

## 问题

原 `inode_get()` 在全局 inode 表锁内遍历全部内存 inode，直到找到匹配 inode 号。命中位置越靠后，临界区越长；inode 常驻数量增加时，每次 get 的成本线性增长。该扫描与引用计数增加、对象创建共用全局锁，因而既扩大单次查找成本，也扩大并发争用窗口。

本轮只优化内存对象查找，不改变磁盘 inode 格式、块映射、目录语义或分配算法。官方 `src/fs/test/inode_test.cpp` 与 `cache_test.cpp` 均保持未修改。

## 设计

新增 64 个固定哈希桶，每个桶保存 `Inode.hash_node` 链表。桶号采用乘法散列 `(inode_no * 2654435761U) % 64`。原有全局 `head` 链表继续保留，用于生命周期遍历和调试；两条链表由同一把全局 inode 表锁保护。

`inode_get()` 只遍历对应桶。找到非 `deleting` 的对象后，在锁内增加引用计数；未找到时创建对象，并同时插入全局链表和哈希桶。`inode_put()` 在确认最后一个引用并完成磁盘链接检查后，同时摘除两条链表，再释放对象。创建、查找、删除的发布顺序和原有 `deleting` 规则不变。

固定桶数量避免动态扩容与回收复杂度。哈希冲突只增加桶内扫描，不会返回错误对象；inode 号相等且未删除仍是唯一命中条件。内存索引不是持久化结构，重启后由 `init_inodes()` 重新建立，不需要恢复协议。

## 正确性验证

新增 `src/fs/bench/inode_index_test.cpp`：

- 初始化 512 个有效磁盘 inode，8 个线程同时获取此前未缓存的 inode 257，验证只创建一个内存对象、所有指针相同、引用计数等于线程数。
- 将 511 个有效 inode 全部常驻，8 个线程各执行 20,000 次交错获取/释放，核对对象指针、inode 号和最终引用计数；根 inode 额外保留 `inodes.root` 引用。
- 最终实现连续重复 20 次，全部输出 `inode_index_test: OK`，汇总为 `runs=20 failures=0`，见 [并发重复日志](logs/inode-index-repeat.log)。

官方 `inode_test` 八项与 `cache_test` 23/23 通过。严格 `-fsanitize=undefined -fno-sanitize-recover=all` 构建下，索引测试、索引基准、官方 inode 测试和官方缓存测试均返回 0，见 [UBSan 日志](logs/inode-index-ubsan.log)。

## 性能实验

`src/fs/bench/inode_index_bench.cpp` 将 1023 个有效 inode 全部常驻，分别测量最新插入 inode 的 MRU 查找、最老 inode 的尾部查找和确定性混合访问。所有 inode 已加载，测量阶段模拟设备读写次数均为 0，因此结果隔离内存索引成本。

基线与优化版使用同一基准和编译选项，在原生 WSL 文件系统交替运行五轮，偶数轮反转顺序。复现入口为 `scripts/inode_index_ab.sh BASELINE_ROOT OPTIMIZED_ROOT`。五轮中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| MRU：最新 inode | 0.048 μs/op | 0.050 μs/op | 增加 4.17% |
| 尾部：最老 inode | 1.903 μs/op | 0.063 μs/op | 降低 96.69% |
| 混合访问 | 0.884 μs/op | 0.070 μs/op | 降低 92.08% |

原始记录见 [五轮 A/B 日志](logs/inode-index-ab.log)。MRU 回退是明确取舍：原线性表把最新 inode 放在表头，一次比较即可命中；哈希桶必须计算桶号并遍历桶链。该基准下多出的绝对成本约为 0.002 μs/op，但百分比回退仍应保留。尾部和混合负载消除了大量无效比较，是本次索引的主要收益来源。本轮不宣称所有访问模式都提速。

## 边界与完整回归

哈希索引保持单一全局表锁，没有引入无锁查找、每桶锁或新的锁顺序。`deleting` 对象不可被查找命中，最终回收仍由引用计数和磁盘链接数决定。每个内存 inode 多一个链表节点，桶数组为固定静态开销；磁盘格式、WAL、checkpoint 和恢复协议均未改变。

完整串行门禁已纳入 `inode_index_test` 与 `inode_index_bench`，并返回 0，见 [完整门禁日志](logs/inode-index-full-gate-final.log)。Lab1 三次 `Usage` 均为 1186；Lab2/Lab3、Lab5 官方 23 项、Lab6 官方八项、目录扫描、inode 分配、缓存交接、22 点掉电注入和 Final 的 `USERTESTS`、`MMAPTEST`、`SHELL_IO`、`CONSOLE_EOF` 全部通过。
