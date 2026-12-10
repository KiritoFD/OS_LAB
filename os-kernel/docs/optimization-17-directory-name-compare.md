# 内核优化记录 17：目录名称固定槽内联比较

日期：2026-11-30。基线：WSL 原生副本 `/root/OS_LAB-opt17-baseline`（由 Windows 提交 `a02f78b` 导出）；优化：`/root/OS_LAB-opt17-work`。构建和测试均在 WSL2 原生目录完成，QEMU raw 镜像保持串行访问。

## 问题与目标

`directory_lookup()` 按块扫描目录后，对每个 16 字节 `DirEntry` 调用跨翻译单元的 `strncmp(de->name, name, FILE_NAME_MAX_LENGTH)`。目录名槽固定为 14 字节，比较逻辑可以内联，但必须保持 `strncmp` 的精确语义：逐字节比较；首次不同立即不等；相同字节遇到 NUL 时立即相等；NUL 后的字节不参与比较；14 字节全部相同且没有 NUL 时也相等。

目标只是消除每个存活目录项的外部函数调用，不改变目录格式、扫描顺序、锁、稀疏洞处理、重复名拒绝或最早空洞复用。官方 `cache_test`、`inode_test` 未修改。

## 实现

`src/fs/inode.c:455-466` 新增 `static INLINE bool directory_name_equal()`，在 `FILE_NAME_MAX_LENGTH == 14` 的固定槽内直接比较；`src/fs/inode.c:503` 用它替换原来的 `strncmp()`。辅助函数不读取 NUL 后的字节，也不依赖调用方提供额外终止符。

`nm -u` 检查显示，基线 `inode.c.o` 仍引用 `strncmp`，优化后的目标文件不再引用该符号。该检查证明调用确实被消除，而不是仅更换了源码写法。

## 正确性验证

新增 `test_name_comparison_semantics()`（`src/fs/bench/inode_lookup_test.cpp:194-279`）直接写入原始目录槽，覆盖正常插入会归一化或隐藏的边界：

- 完整 14 字节且无 NUL 的名称精确命中。
- 仅最后一个字节不同的两个完整长度名称。
- NUL 终止前缀不能匹配完整 14 字节名称。
- 空名称使用 early-NUL 语义，重复空名称仍被拒绝。
- NUL 后的非零残留在查询和目录项两侧均不影响相等。
- NUL 前的不匹配不能被忽略。
- 公共前缀名称 A/B 与不存在名称 C。
- 首字节不匹配。

基线和优化版均输出 `inode_lookup_names: full14 empty NUL-tail common-prefix OK` 与 `inode_lookup_test: OK`。同一测试在严格 UBSan 下连续重复 20 次全部通过，见 [重复测试日志](logs/inode-directory-name-repeat.log)。扩展 UBSan 回归还覆盖目录间接块映射、既有目录扫描、inode 映射、官方 inode 八项、普通文件 I/O、22 点掉电注入、官方缓存 23 项、目录基准、内存 inode 索引、文件表和缓存交接，见 [UBSan 日志](logs/inode-directory-name-ubsan.log)。

## 性能实验

复用 `inode_directory_bench`，在相同 Mock `-O1 + UBSan` 构建下交替运行九轮，偶数轮反转基线/优化顺序。基准覆盖 12、32、140 个目录数据块的首项、末项和未命中查找。

| 工作负载 | 基线中位 | 优化后中位 | 变化 |
|---|---:|---:|---:|
| 12 块首项 | 0.083 μs/op | 0.086 μs/op | 增加 3.61%，绝对差 0.003 μs/op，噪声范围 |
| 12 块末项 | 2.041 μs/op | 1.634 μs/op | 降低 19.94% |
| 12 块未命中 | 1.963 μs/op | 1.299 μs/op | 降低 33.83% |
| 32 块首项 | 0.086 μs/op | 0.083 μs/op | 降低 3.49%，噪声范围 |
| 32 块末项 | 14.763 μs/op | 13.726 μs/op | 降低 7.02% |
| 32 块未命中 | 14.495 μs/op | 12.893 μs/op | 降低 11.05% |
| 140 块首项 | 0.086 μs/op | 0.085 μs/op | 降低 1.16%，噪声范围 |
| 140 块末项 | 62.470 μs/op | 56.432 μs/op | 降低 9.67% |
| 140 块未命中 | 61.818 μs/op | 54.878 μs/op | 降低 11.23% |

九轮中基线与优化版的缓存 acquire/release、间接块 acquire 和模拟设备读写集合完全一致，收益来自逐项外部调用消除，不是减少 I/O。优化版个别样本仍慢于当轮基线，因此不宣称逐轮稳定提速；首项只比较少量名称，差异处于噪声范围。原始样本见 [A/B 日志](logs/inode-directory-name-ab.log)，中位数、变化、所有权和设备计数见 [统计结果](logs/inode-directory-name-ab-summary.log)。

## 边界与完整回归

固定槽比较仍线性扫描名称槽，最坏每次比较检查 14 字节；大目录末项和未命中的总成本仍随目录项数增长。该优化不引入名称哈希、持久化索引或额外缓存对象。

`docs/tools/verify_all.sh` 已要求新的名称语义标记与原有 `inode_lookup_test: OK` 同时出现，并继续执行三轮目录基准和 Final QEMU 回归。完整串行门禁证据见 [完整门禁日志](logs/inode-directory-name-full-gate.log)。
