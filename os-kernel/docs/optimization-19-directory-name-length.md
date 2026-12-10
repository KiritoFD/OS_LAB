# 优化 19 实验：目录名称长度预计算（未采用）

日期：2026-12-01。基线：提交 `8b20090` 中的 `inode.c`；最终源码未保留候选实现。

## 假设与候选

上一轮已把固定 14 字节槽比较内联，避免了每个目录项的外部 `strncmp` 调用。此候选尝试在 `directory_lookup()` 开始时只扫描一次查询名，得到 `name_length`，之后每个存活目录项只比较 `name_length` 个字节，并在名称不足 14 字节时检查目录项对应位置是否为 NUL。14 字节无 NUL 时比较完整槽。

该规则保留 early-NUL 语义：查询字符串或目录项先遇到 NUL 时，NUL 后字节不参与比较；若两侧 NUL 位置不同，则不相等。候选不改变目录格式、扫描顺序、稀疏洞、重复名或缓存所有权。

## 正确性验证

基线和候选均以测试树相同的 UBSan 配置构建，`inode_lookup_test` 均通过；两侧各运行 20 次，`failures=0`。测试覆盖 14 字节无 NUL、末字节差异、查询/目录项 early-NUL、空名称、NUL 后残留和公共前缀。新增原始槽为目录项 `pre\0...`，查询 `pref` 必须失败，以验证目录项早于查询终止符的情形。

完整串行门禁在撤回候选后的最终源码树通过：Lab1 三轮均 PASS（Usage 1186），Lab2、Lab3 均通过，Final 标记为 `USERTESTS: OK`、`MMAPTEST: OK`、`SHELL_IO: OK`、`CONSOLE_EOF: OK`。

## 九轮交替 A/B

在 WSL 原生目录使用同一 Mock `-O1 + UBSan` 构建，基线与候选交替九轮，每轮覆盖目录首项、末项和未命中；缓存 acquire/release、间接块获取及设备 I/O 计数完全一致。中位变化为：

| 负载 | 基线 | 候选 | 变化 |
|---|---:|---:|---:|
| 12 块首项 | 0.135 | 0.132 μs/op | -2.22% |
| 12 块末项 | 2.583 | 2.480 μs/op | -3.99% |
| 12 块未命中 | 2.055 | 2.112 μs/op | +2.77% |
| 32 块首项 | 0.133 | 0.132 μs/op | -0.75% |
| 32 块末项 | 15.402 | 15.330 μs/op | -0.47% |
| 32 块未命中 | 14.267 | 14.344 μs/op | +0.54% |
| 140 块首项 | 0.135 | 0.136 μs/op | +0.74% |
| 140 块末项 | 65.287 | 64.577 μs/op | -1.09% |
| 140 块未命中 | 59.650 | 59.876 μs/op | +0.38% |

变化方向混合、幅度小，未显示可分辨且一致的性能改善。候选还为每次查询引入一次长度预扫描；对非常短的名称，这项工作可能抵消缩短逐项比较的收益。故候选已撤回，只保留新增的 early-NUL 测试。不得把此实验表述为已经采用的优化。

## 证据

- `inode-directory-name-length-ab.log` 与 `inode-directory-name-length-ab-summary.log`：九轮原始样本、统计和所有权/I/O 计数。
- `inode-directory-name-length-baseline-repeat.log`、`inode-directory-name-length-candidate-repeat.log`：两侧各 20 次严格 UBSan。
- `inode-directory-name-length-test.log`：最终源码目录语义测试输出。
- `inode-directory-name-length-full-gate.log`：最终源码完整串行门禁。
