# 竞赛交付审计

> 2026-12-26 · 当前开发与交付分支为 `main`。[交付计划](FINAL-PLAN.md)和[验证记录](FINAL-VALIDATION.md)列出本轮实现与实测范围。以下阶段记录保留当时的提交、路径与测试口径。

审计日期：2026-12-11　范围：GitHub 外层仓库内的 `os-kernel/` 发布快照

## 结论

工程、设计文档、过程资料和自动化验证已在 GitHub 外层仓库的独立发布快照中保存。2026-12-11 从该快照在 WSL2 Ubuntu 原生文件系统重建 musl、AArch64 内核、用户程序和磁盘镜像，完整串行门禁返回 0。发布快照不含 Git 元数据、构建目录、生成库或磁盘镜像，构建脚本可从源码重新生成这些产物。

## 赛题逐项对应

| 赛题要求 | 交付位置 | 审计结果 |
|---|---|---|
| 完整内核工程 | `src/`、`boot/`、`musl/`、`CMakeLists.txt`、`virt.dts` | 通过；包含内核与用户态源码 |
| 有代码注释的源代码 | `src/kernel/`、`src/fs/`、`src/aarch64/` 等 | 通过；关键数据结构、锁语义和提交协议有注释 |
| 辅助编译文件 | 根与子目录 CMake、`boot/generate-image.py`、`src/linker.ld` | 通过；干净 libc 与镜像重建成功 |
| 辅助环境文件 | `scripts/setup-wsl.sh`、`Dockerfile`、`.gitattributes` | 通过；依赖安装需显式 `--install`，POSIX 文件强制 LF |
| 搭建思路过程 | `docs/DESIGN.md`、`docs/HANDOVER.md` | 通过；从裸机启动到 Final 集成与优化阶段 |
| 各模块设计方案 | `docs/DESIGN.md` 第 3–8 节 | 通过；内存、进程、并发、设备、文件系统和用户接口 |
| 实现重点与创新点 | `docs/DESIGN.md` 第 10 节、优化记录 | 通过；索引、checkpoint I/O、分配提示、目录按块扫描与间接块映射保留、inode 滚动提示与表块分组、缓存原子交接、内存 inode 哈希索引、位图分组字扫描、inode 写入元数据同步合并、普通文件受限缓冲分块修复、inode 按 bitmap 块批量清理、单次 inode I/O 间接块映射复用、有界缓存事务对象池、文件表有界空闲栈、目录名称固定槽内联比较、目录名称长度候选实验与否决依据、自旋锁优化实验与否决依据、生命周期和崩溃注入 |
| 功能与性能测试 | `docs/logs/`、`docs/assets/`、优化记录 | 通过；真实日志、A/B 数据、22 点掉电注入和 Final 重复回归 |
| 阶段过程资料 | `docs/optimization-01-baseline.md`、`docs/optimization-02-cache-index.md`、`docs/optimization-03-allocation-hint.md`、`docs/optimization-04-directory-scan.md`、`docs/optimization-05-inode-allocation.md`、`docs/optimization-06-cache-handoff.md`、`docs/optimization-07-inode-index.md`、`docs/optimization-08-inode-alloc-scan.md`、`docs/optimization-09-bitmap-word-scan.md`、`docs/optimization-10-inode-write-sync.md`、`docs/optimization-11-file-io-chunking.md`、`docs/optimization-12-inode-clear-batch.md`、`docs/optimization-13-inode-map-retention.md`、`docs/optimization-14-cache-object-pool.md`、`docs/optimization-15-directory-map-retention.md`、`docs/optimization-16-file-table-freelist.md`、`docs/optimization-17-directory-name-compare.md`、`docs/optimization-18-spinlock-atomic-acquire.md`、`docs/optimization-19-directory-name-length.md`、`docs/reliability-final-races.md`、`docs/HANDOVER.md` | 通过 |
| 开发历史 | Git 提交记录 | 部分受限；优化 12–16 原提交对象在本地回退后丢失，成果已从 WSL 工作树恢复并另存提交，不能等同于完整逐提交历史 |
| 实验报告 | `docs/24300240055-lab0.md` 至 `lab6.md`、`final.md` 及 PDF | 通过；截图由真实日志生成 |
| GitHub 公开代码与文档 | 外层仓库 `KiritoFD/OS_LAB` 的 `os-kernel/` | 已发布；来源内层工作副本提交 `d0cd6d8`，包含导出时未提交修改，未复制内层 Git 元数据 |

## 自动化检查

执行 `python3 scripts/audit.py` 的结果：

- 219 个必需文件全部存在。
- README、总体设计、交接文档、竞赛审计、工具说明和各优化记录中的本地 Markdown 链接无断链。
- 419 个第一方文本文件扫描未发现私钥、URL 内嵌凭证或常见令牌模式。
- 已保存日志中的 `cache_alloc_test: OK`、`cache_crash_test: OK`、23/23 缓存测试、目录正确性测试、`inode_alloc_test: OK`、20 次 inode 并发重复测试、缓存 handoff 测试与 20 次重复、`inode_index_test: OK` 与 20 次重复、严格 UBSan、三类分配与目录基准、inode 分配、缓存交接、内存 inode 索引、表块分组扫描、位图分组字扫描、inode 写入同步合并 A/B、普通文件 I/O 基线失败与恢复、20 次重复与严格 UBSan、inode 清理批量释放测试与 20 次重复、五轮 A/B、三轮基准、严格 UBSan、完整门禁、间接块映射测试与 20 次重复、五轮 A/B、三轮门禁基准、22 个恢复点、完整门禁、事务对象池独立测试、官方缓存 23 项、20 次重复、严格 UBSan 与 22 个恢复点、五轮和九轮 A/B 及统计、完整门禁、目录间接块映射独立测试与 20 次重复、严格 UBSan 与 22 个恢复点、九轮 A/B 及统计、三轮门禁基准、完整门禁、文件表基线失败与独立测试、20 次重复、严格 UBSan 与 22 个恢复点、九轮 A/B 及统计、三轮门禁基准、完整门禁、目录名称固定槽独立测试、20 次重复、严格 UBSan 与 22 个恢复点、九轮 A/B 及统计、目录项提前 NUL 测试、名称长度候选基线和候选各 20 次严格 UBSan、九轮 A/B 及完整门禁、真实自旋锁独立测试、基线与候选各 20 次重复、三负载九轮 A/B 及统计、反汇编与最终完整门禁、30 轮 Final 重复汇总和 Final 六项标记均存在。
- 三十五个公开执行入口在发布快照 Git 索引中保留 `100755` 模式，并通过 `bash -n` 或 Python 语法检查。2026-12-11 干净构建和课程总门禁的原始结果见本目录的 `gate-image-build.log`、Lab1–Lab3 门禁日志、Lab5/Lab6 与专项测试日志、`final-build.log` 和 `final-regression-native.log`。
- `git diff --check` 无源代码空白错误；`docs/logs/*.log` 作为原始生成证据保留编译图和测试输出的行尾空格，并在 `.gitattributes` 中单独豁免 `blank-at-eol` 检查。

扫描不读取 `.git/config`，不回显匹配内容，也不替代发布前对目标平台凭证的检查。`musl/` 与引导固件作为第三方材料保留各自许可；`boot/COPYING.linux` 和 `boot/LICENCE.broadcom` 均在交付中。

## 功能验证

| 验证 | 本轮结果 | 证据 |
|---|---|---|
| GitHub `os-kernel/` 干净快照重建 | WSL2 Ubuntu 原生目录中重新构建 musl、内核、用户程序与磁盘镜像成功 | `libc-build.log`、`gate-image-build.log`、`final-build.log` |
| 干净 libc + 内核 + 用户程序 + raw 镜像重建 | 成功 | [reproducible-build.log](logs/reproducible-build.log) |
| Lab1 三次分配器压力 | 三次 PASS，Usage=1187/1185/1188 | `docs/logs/spinlock-full-gate.log` 与对应 Lab1 门禁日志 |
| Lab2 进程 | `proc_test PASS` | Lab2 门禁日志 |
| Lab3 用户虚拟内存 | `vm_test PASS`、`user_proc_test PASS` | Lab3 门禁日志 |
| Lab5 缓存 | 23/23 | `lab5-cache-test.log` |
| Lab6 inode | 八项通过，无 error/fatal | `lab6-inode-test.log` |
| checkpoint 掉电注入 | 22/22 | `cache-crash-injection.log` |
| 块分配正确性 | 回绕精确复用、64-bit 字与 bitmap 块边界、四线程并发 12 轮、重复 20 次与严格 UBSan 通过 | `cache-alloc-test.log`、`cache-alloc-scan-repeat.log`、`cache-alloc-scan-ubsan.log` |
| 目录扫描正确性 | 300 项、块边界、空洞、稀疏块、重复名、最早空洞复用及 UBSan 通过 | `inode-lookup-test.log`、`inode-lookup-ubsan.log` |
| 目录名称固定槽比较与长度候选否决 | 14 字节无 NUL、空名称、NUL 后残留、公共前缀、early-NUL 不匹配、基线与候选各 20 次严格 UBSan；九轮 A/B 无一致收益，候选已撤回 | `inode-directory-name-repeat.log`、`inode-directory-name-ubsan.log`、`inode-directory-name-length-ab-summary.log`、`inode-directory-name-length-test.log` |
| 真实自旋锁 | 基础状态、8 线程互斥、10,000 次跨线程交接；基线与候选各 20 次严格 UBSan；三负载九轮 A/B 后否决候选 | `spinlock-test.log`、`spinlock-repeat.log`、`spinlock-baseline-repeat.log`、`spinlock-ab.log` |
| inode 分配正确性 | 回绕、非连续精确复用、表块边界、四线程 8 轮、重复 20 次与严格 UBSan 通过 | `inode-alloc-test.log`、`inode-alloc-repeat.log`、`inode-alloc-ubsan.log`、`inode-alloc-scan-repeat.log`、`inode-alloc-scan-ubsan.log` |
| 缓存所有权交接 | 八线程、五倍缓存阈值、并发淘汰、全量复读、重复 20 次与严格 UBSan 通过 | `cache-handoff-test.log`、`cache-handoff-repeat.log`、`cache-lock-ubsan.log` |
| 内存 inode 索引 | 八线程同键获取、511 个常驻 inode 交错访问、重复 20 次与严格 UBSan 通过 | `inode-index-test.log`、`inode-index-repeat.log`、`inode-index-ubsan.log` |
| inode 写入同步 | 8 块新建、提交前可见性、首次间接块分配、相同大小覆盖、重复 20 次与严格 UBSan 通过 | `inode-write-test.log`、`inode-write-repeat.log`、`inode-write-ubsan.log` |
| 普通文件大块 I/O | 基线失败复现、0–10000 字节边界、跨块、短读、O_APPEND、复制/分配失败、重复 20 次与严格 UBSan 通过 | `file-io-baseline-failure.log`、`file-io-test.log`、`file-io-repeat.log`、`file-io-ubsan.log` |
| inode 清理批量释放 | 最大 141 块、重复/无效块、幂等、立即写、跨 bitmap 块、分配提示、重复 20 次与严格 UBSan 通过 | `inode-clear-test.log`、`inode-clear-repeat.log`、`inode-clear-ubsan.log` |
| inode 间接块映射复用 | 直接/间接边界、完整 140 块、稀疏洞、EOF、零长度、覆盖写、首次间接追加、并发读写、重复 20 次与严格 UBSan 通过 | `inode-map-test.log`、`inode-map-repeat.log`、`inode-map-ubsan.log` |
| 目录间接块映射保留 | 12/140 块边界、最大目录、稀疏洞、洞后重复名拒绝、最早空洞复用、精确获取次数与所有权平衡、重复 20 次与严格 UBSan 通过 | `inode-directory-test.log`、`inode-directory-repeat.log`、`inode-directory-ubsan.log` |
| 缓存事务对象池 | 顺序与八线程并发预热后零分配、32/128 池上限、溢出不增长、两类分配失败恢复、重复 20 次与严格 UBSan 通过 | `cache-pool-test.log`、`cache-pool-repeat.log`、`cache-pool-ubsan.log` |
| 文件表空闲栈 | 65,536 项耗尽、LIFO、dup 延迟发布、交错步长完整排空、八线程 40,000 次分配无重复、重复 20 次与严格 UBSan 通过 | `file-table-baseline-test.log`、`file-table-test.log`、`file-table-repeat.log`、`file-table-ubsan.log` |
| 性能基准 | 三轮完成，后端数据校验通过 | `optimization-cache-results.log`、`cache-alloc-scan-results.log`、`inode-write-results.log`、`inode-clear-results.log`、`inode-map-results.log`、`inode-directory-results.log`、`file-table-results.log` |
| Final 可靠性 | 30 轮重复回归，逐轮五个标记全部通过 | `final-repeat-summary.log` |
| Final QEMU | 六项 OK，另实际验证普通文件命令和 Console inode 设备读写 | `final-regression-native.log`、`final-qtests-output.log`、`final-filesystem-smoke.png` |

最终标记：

```text
USERTESTS: OK
MMAPTEST: OK
SHELL_IO: OK
CONSOLE_EOF: OK
FILESYSTEM_SMOKE: OK
DEVICE_FILE: OK
```

性能结论以 [A/B 原始日志](logs/optimization-ab.log) 为准：单块和十块事务中位耗时分别降低 6.69% 和 19.74%，对应 checkpoint 设备读降为 0；热查找处于噪声范围，不单独宣称显著提速。块分配五轮 A/B 见 [分配 A/B 日志](logs/optimization-alloc-ab.log)：顺序分配、尾部复用和近满位图扫描分别降低 98.76%、98.46%、99.84%，设备读写次数不变。目录五轮 A/B 见 [目录 A/B 日志](logs/optimization-inode-ab.log)：末项和未命中查找分别降低 94.60% 和 94.61%，每次查找的缓存 acquire/release 从 1,664 次降至 52 次，设备读写次数不变；首项对照基本不变。inode 分配五轮 A/B 见 [inode 分配 A/B 日志](logs/inode-alloc-ab.log)：顺序分配、尾部释放复用和高占用表精确复用分别降低 98.87%、97.82%、32.49%，设备读分别从 64,367/65,536/192 降为 127/0/127，写次数不变。缓存原子交接五轮 A/B 见 [缓存交接 A/B 日志](logs/cache-lock-ab.log)：单块事务、十块事务和热缓存查找的中位耗时分别降低 9.48%、9.98%、49.62%，设备读写次数均不变；后两轮存在主机噪声和单轮回归，不宣称逐轮稳定提速。内存 inode 索引五轮 A/B 见 [inode 索引 A/B 日志](logs/inode-index-ab.log)：尾部与混合查找分别降低 96.69%、92.08%，MRU 增加 4.17%，测量阶段设备读写均为 0；MRU 回退已明确记录，不宣称所有模式提速。inode 表块分组扫描五轮 A/B 见 [分组扫描 A/B 日志](logs/inode-alloc-scan-ab.log)：高占用表精确复用降低 69.06%，尾部复用降低 0.96%，顺序分配增加 3.35%，设备读写次数均不变；优化版有一轮扫描慢于当轮基线，不宣称逐轮稳定提速。块分配位图分组字扫描的初始无快速路径实现见 [初始 A/B 日志](logs/cache-alloc-scan-ab-initial.log)，顺序分配和尾部复用分别回退 3.09%、4.07%；加入首 bit 快速路径后的最终五轮结果见 [位图扫描 A/B 日志](logs/cache-alloc-scan-ab.log)：顺序分配降低 5.28%，尾部复用增加 0.34%（基本不变），近满位图全表扫描降低 99.42%，约 173.3 倍，三类设备读写次数均不变。inode 写入同步合并五轮 A/B 见 [写入 A/B 日志](logs/inode-write-ab.log)：新建 4 KiB 和间接块边界追加 3.5 KiB 分别降低 18.81% 和 16.78%，inode 元数据同步分别从 17 次/操作和 9 次/操作降为 1 次/操作，三类设备读写次数均不变；相同大小覆盖的操作计数不变，其时间差不作收益声明。inode 清理批量释放五轮 A/B 见 [清理 A/B 日志](logs/inode-clear-ab.log)：单块基本持平，12 个直接块和最大文件中位耗时分别降低 46.96% 和 87.73%，后两类 `free()` 调用从 12/141 次降为一次 `free_many()`；事务设备读写次数不变，立即写测试中最大文件 bitmap 写从 141 次降为 1 次。单次 inode I/O 间接块映射复用五轮 A/B 见 [映射 A/B 日志](logs/inode-map-ab.log)：128 间接块读取、完整 140 块读取和 8 块间接覆盖写分别降低 25.63%、22.20% 和 9.37%，间接块 acquire 分别从 128/128/8 次降为 1 次，数据块同步次数不变。完整文件读取设备读从 70,000 增至 70,500 次，即每操作多 1 次；单间接块读取增加 3.52%，绝对差 0.010 μs/op。两项取舍均明确记录，不宣称所有模式或设备 I/O 均改善。有界缓存事务对象池的统一 `-O2` 九轮 A/B 见 [对象池 A/B 日志](logs/cache-pool-ab.log)：单块事务和热查找基本持平，十块事务中位耗时降低 2.28%，设备读写次数不变；默认 UBSan 构建的五轮结果见 [UBSan A/B 日志](logs/cache-pool-ab-sanitized.log)，单块和十块分别增加 4.01%/1.42%，因此只宣称预热后稳态堆分配为 0，不宣称单块路径或所有构建配置提速。目录间接块映射保留九轮 A/B 见 [目录映射 A/B 日志](logs/inode-directory-ab.log)：32 块目录末项/未命中分别降低 13.71%/12.93%，140 块目录分别降低 21.33%/20.16%，直接目录和首项基本持平。140 块完整扫描总获取从 804,000 降至 423,000，间接块获取从 384,000 降至 3,000；但保留间接块多占一个缓存槽，完整扫描每操作增加一次模拟设备读，写次数不变。优化版首轮存在慢样本，因此不宣称逐轮稳定提速或设备 I/O 改善。文件表有界空闲栈九轮 A/B 见 [文件表 A/B 日志](logs/file-table-ab.log)：单槽稳态 0.088 → 0.085 μs/op（降低 3.41%，噪声范围），保留前 32,768/65,535 个槽位时尾部回收分别从 32.270/64.639 μs/op 降至 0.085/0.084 μs/op（降低 99.74%/99.87%）。尾部收益来自确定性前缀扫描消除；该 Mock `-O1 + UBSan` 基准不涉及块设备，不宣称磁盘 I/O 改善或单槽稳态显著提速。目录名称固定槽内联比较九轮 A/B 见 [名称比较 A/B 日志](logs/inode-directory-name-ab.log)：12 块目录末项/未命中分别降低 19.94%/33.83%，32 块目录降低 7.02%/11.05%，140 块目录降低 9.67%/11.23%；首项绝对差不超过 0.003 μs/op，处于噪声范围。缓存所有权和模拟设备读写次数均不变，优化版个别样本仍慢于当轮基线，因此不宣称逐轮稳定提速。单次原子自旋锁获取候选九轮 A/B 见 [自旋锁 A/B 日志](logs/spinlock-ab.log)：稳态获取/释放中位仅降低 0.04%（噪声范围），已持锁失败路径增加 54.82%，8 线程竞争中位降低 22.62% 但波动明显。基线与候选各通过 20 次严格 UBSan；因稳态无收益且失败路径回退，候选撤回，最终保留基线实现。这是 WSL x86-64 微基准，不代表 QEMU 端到端性能。

## 未覆盖项与发布前检查

- 本地 WSL2 Ubuntu 原生构建与课程串行总门禁已在 2026-12-11 通过；Dockerfile 已提供，但本轮未执行 Docker 构建。
- 没有在真实 AArch64 开发板或真实掉电硬件上测试，文件系统可靠性结论限于课程块设备契约。
- 共享文件页注册表、固定哈希桶、固定 65,536 项文件表、eager Exec、无交换空间等限制已在设计文档公开。
- 发布流程由外层 GitHub 仓库的本地 PowerShell 入口 `scripts/verify-wsl.ps1` 驱动。它把源码快照复制到 WSL `/tmp` 原生目录，执行审计和串行门禁，成功后同步最新日志；不要求 GitHub Actions 或在 `/mnt/g` 构建。
