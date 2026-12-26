# 交接文档（Handover）

> 2026-12-26 · 当前开发与交付分支为 `main`。[交付计划](FINAL-PLAN.md)和[验证记录](FINAL-VALIDATION.md)列出本轮实现与实测范围。以下阶段记录保留当时的提交、路径与测试口径。

> 更新时间：2026-11-30　维护者：肖阳（24300240055）

## 1. 当前状态

所有实验均在本地 WSL2 Ubuntu 24.04 LTS 原生目录中构建和运行；当前优化工作副本为 `/root/OS_LAB-opt18-work`，Windows 交付仓库为 `G:\GitHub\OS_LAB\kernel`。干净克隆的通用构建路径仍可写为 `/root/OS_LAB`。不在 `/mnt/g` 上构建或运行 QEMU。

Lab0–Lab6 与 Final 的实现和自动回归已经完成。`docs/tools/verify_all.sh` 完整串行门禁返回 0：Lab1 三次均通过，Lab2 `proc_test PASS`，Lab3 `vm_test PASS` 和 `user_proc_test PASS`，Lab5 `cache_test` 23/23，Lab6 `inode_test` 八项全部通过，块分配回绕/并发测试、目录扫描与名称固定槽语义测试、目录间接块映射保留测试、inode 分配回绕/并发测试、内存 inode 索引并发测试、缓存所有权交接压力测试、inode 写入同步合并测试、普通文件大块 I/O、inode 清理批量释放、间接块映射保留、有界事务对象池和文件表空闲栈测试通过，Final 的 `USERTESTS`、`MMAPTEST`、`SHELL_IO`、`CONSOLE_EOF`、`FILESYSTEM_SMOKE`、`DEVICE_FILE` 全部通过。Final 的集成断言实际创建目录、重定向写文件、读回内容、核对目录列表，并通过 Console inode 验证设备文件读写。共享文件页引用回滚、inode 滚动提示和内存 inode 哈希索引也均重新通过回归。

Markdown 报告、真实日志渲染截图和 PDF 均已生成。已按官方 Lab0–Lab6 与 LabFinal 页面逐项核对任务、报告要点和实际证据，审计结果见第 7 节。

Git 历史恢复说明：本地对象库在优化 17 期间回退至 `d0e2bfd`，优化 12–16 的提交对象已不可从该对象库恢复。源码、测试、文档和原始证据从 `/root/OS_LAB-opt17-work` 恢复，并另存为 `stash@{0}`（`e3cb8bb`，不得删除）。后续以恢复提交和独立优化提交补回工作成果；这不等于恢复了原有逐提交历史，公开前必须如实保留这一限制。

## 2. 环境与构建

目标机：QEMU `virt`、4×Cortex-A72、4 GiB、GICv3。交叉编译器 aarch64-linux-gnu-gcc 13.3.0，CMake 3.28.3，Ninja 1.11.1，QEMU 8.2.2。

```bash
cd /root/OS_LAB
cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0
cmake --build build --target libc -j4
cmake --build build --target image -j4
bash docs/tools/verify_all.sh /root/OS_LAB
```

QEMU raw 镜像必须串行访问，不能并行启动多个测试实例。`qtests.py` 会等待 shell 提示符，验证 Exec 环境字符串，再运行 `usertests`、`mmaptest`、重定向、多级管道、退格、Ctrl-U 和 Ctrl-D。

## 3. 报告与证据

报告位于 `docs/24300240055-lab0.md` 至 `lab6.md` 以及 `24300240055-final.md`。截图由 `docs/tools/render_log.py` 从真实日志生成，位于 `docs/assets/`；原始日志位于 `docs/logs/`。PDF 使用 `docs/tools/md2pdf.py` 生成。

```bash
python3 docs/tools/md2pdf.py docs/24300240055-final.md
```

正式结果以日志和截图为准，不采用旧报告中的历史数字。Lab1 报告已更新为三次 1186；Lab3 报告已更新为最近一轮四核与 22 进程计数。

## 4. 关键设计决策

1. 调度器入口持 `sched_lock`，退出路径必须持锁调用 `sched(ZOMBIE)`；PID 在旧栈不可达后延迟回收。
2. `DEEPSLEEPING` 保护已提交的 VirtIO DMA 和单页文件系统 I/O；普通等待保持可打断并检查返回值。
3. Console 使用单一 UART 消费者保序，按完整行返回；退格、Ctrl-U 和持久 EOF 均已回归。
4. Fork 私有页使用 COW，共享零页不可写；共享文件页通过 inode 号和偏移共享物理帧。
5. Exec 复制 `argv/envp` 实际文本，按 `PF_X` 设置 NX；全部成功后才关闭 CLOEXEC fd 并释放旧地址空间。
6. `sbrk` 返回旧 heap 终点；增长按需缺页，缩小取消映射完整移除的页。
7. 日志缓存使用事务私有快照、版本号和 WAL checkpoint；恢复只重放有效日志头。
8. 块分配使用原子滚动提示减少重复扫描；提示不是权威状态，位图锁和完整回绕扫描保证正确性。
9. 缓存 `users` 是所有者与等待者的原子计数，获取时在全局锁内发布，淘汰器也在全局锁内读取；释放先解锁再减计数，避免交接期间回收。
9. VirtIO 完成中断先 ACK 再回收 used ring，避免新完成在回收结束后被陈旧 ACK 清除。
10. PL011 接收寄存器只由 CPU 0 轮询，避免多核破坏性读取同一字节而注入杂散控制台输入。

## 5. 已知限制

Exec 当前为 eager ELF 装载；没有交换空间或优先级调度。共享文件页注册表容量固定。文件系统保持课程单块原子写模型，不提供真实硬件掉电级 flush。`DEEPSLEEPING` 与 kill 的竞争经过源码核对，但没有新增专门竞争测试。链接器会提示内核 ELF 存在 RWX LOAD 段，这是当前链接布局警告，不等于用户页默认可执行；用户映射已按 NX 权限处理。

## 6. 提交与同步

Windows 仓库用于保存交付文件和本地 Git 提交；WSL 副本用于构建与测试。修改源码后先同步到 `/root/OS_LAB`，完成回归再把日志、截图和 PDF 同步回 Windows。不要推送远程，也不要把包含凭证的 remote 配置写入报告或提交。

## 7. 官方任务完成审计

| 实验 | 官方任务对应实现 | 实际证据 |
|---|---|---|
| Lab0 | 四核启动、CPU 分支、BSS 清零与基础打印 | `lab0-boot.png`、`lab0-environment.log`，最终回归再次出现四个 CPU |
| Lab1 | `kinit/kalloc_page/kfree_page/kalloc/kfree`、并发与对齐、O(1) 分配释放 | 三次独立 `kalloc_test PASS`，最新 `Usage=1187` |
| Lab2 | 进程树、创建/启动/等待/退出、调度与内核上下文切换 | `proc_test PASS` |
| Lab3 | 四级页表、系统调用、用户上下文、kill/wait、10 ms 抢占与 PID 回收 | `vm_test PASS`、`user_proc_test PASS`，四核工作量计数 |
| Lab4 | VirtIO 请求提交、完成中断、MBR 第二分区解析 | `io_test PASS`、MBR 与文件系统启动日志、真实终端截图 |
| Lab5 | 可打断/不可打断等待、`DEEPSLEEPING`、kill、LRU 块缓存与 WAL checkpoint/recovery | `cache_test` 最终 23/23，Lab2/Lab3 QEMU 回归 |
| Lab6 | inode get/lock/sync/unlock/put、直接/间接块、目录与引用生命周期 | `inode_test` 八项 passed 且无 error/fatal，`cache_test` 23/23 回归 |
| LabFinal | File Descriptor、Fork/Exec、Shell、Console、Pipe、Memory Management、Mmap 与 Bonus | `USERTESTS/MMAPTEST/SHELL_IO/CONSOLE_EOF/FILESYSTEM_SMOKE/DEVICE_FILE` 六项 OK；集成回归验证 mkdir、重定向、cat、ls 与 Console inode 读写 |

审计同时检查了八个 PDF 可打开、页数与文本存在、实际显示图片未越界；Final PDF 共 7 页，文件系统集成测试截图完整显示。报告只使用 HungerG 名称，不披露底层模型；未发现旧远程环境、旧报告工具引用或凭证进入交付文档。

## 8. 块缓存优化与竞赛工程化（2026-11-29）

在完整课程实现之上新增块缓存哈希索引、O(1) 计数、LRU 尾部淘汰、checkpoint 冗余读消除和 `CacheOp` 生命周期修复。官方 `cache_test` 保持未修改，23/23 通过；inode 八项回归通过。新增独立基准与 22 个写入点掉电注入，22/22 恢复为完整旧值或完整新值。

五轮交替 A/B 中位结果：单块事务 2.062 → 1.924 μs/op，十块事务 13.275 → 10.655 μs/op；对应 checkpoint 设备读从 20,000/50,000 降为 0。热查找处于噪声范围，不单独宣称显著提速。证据位于 `docs/logs/optimization-ab.log`、`cache-crash-injection.log` 和 `final-regression-native.log`。优化过程见 `docs/optimization-01-baseline.md` 与 `docs/optimization-02-cache-index.md`。

竞赛首页已重写为 `README.md`，新增 `docs/DESIGN.md` 覆盖搭建思路、模块、实现重点、创新点、性能测试和限制。新增 `scripts/setup-wsl.sh`、`build.sh`、`run.sh`、`verify.sh` 与 `Dockerfile`：环境检查默认只读，只有 `--install` 才安装包；构建可从任意目录运行；交互 QEMU 使用 `flock` 串行保护 raw 镜像。

修复根 CMake 的 `../musl` 遗留路径，改为源目录相对路径并在 specs 中使用绝对 musl 路径；为 POSIX 脚本、sed、头模板、specs、`musl/Makefile` 和 `musl/VERSION` 增加 LF 规则。已从暂存树全新导出并删除 libc 生成目录后完整重建成功，完整串行门禁再次通过。Windows 交付仓与 WSL 原生副本仍须保持同步；不在 `/mnt/*` 上构建或运行 QEMU。

外部托管平台的公开仓库、目标组织和凭证处理尚未确定，因此目前只完成本地可提交、可复现的交付包，没有执行 push 或平台发布。发布前须再次执行 `scripts/audit.py` 和完整回归。

## 9. 块分配扫描优化（2026-11-29）

`cache_alloc()` 原先每次从块号 0 开始扫描位图。新增原子 `alloc_hint` 后，顺序分配从上次位置继续，释放块通过只降不升的 CAS 成为优先候选；分配前移同样使用 CAS，避免覆盖扫描期间并发发布的提示。`num_blocks` 作为回绕哨兵，完整扫描仍覆盖所有块，位图仍是唯一权威状态。

新增 `cache_alloc_test` 验证尾部/首部/中部释放后的精确集合复用，以及四线程并发分配、释放、重分配连续 12 轮无重复且 live 集合不变。新增 `cache_alloc_bench` 覆盖顺序分配、尾部复用和近满位图扫描。五轮交替 A/B 中位结果分别为 127.982 → 1.586、252.083 → 3.890、942.058 → 1.477 μs/op，设备读写次数均不变。

证据位于 `docs/logs/cache-alloc-test.log` 与 `docs/logs/optimization-alloc-ab.log`，设计边界见 `docs/optimization-03-allocation-hint.md`。完整门禁已将该测试和基准纳入 `verify_all.sh`，最终 QEMU 回归日志已同步到交付仓并作为本轮提交证据。

## 10. 目录按块扫描优化（2026-11-29）

目录查找按 512 字节块扫描，每块包含 32 个 `DirEntry`。插入记录首个空槽后仍检查后续项以拒绝重名。`lookup` 输出和 `insert` 返回的下标可直接交给 `remove`。例如槽号 2 对应字节偏移 32，调用方传 2。

新增 `inode_lookup_test` 覆盖 300 项目录、直接/间接块边界、删除空洞、空洞后的重复名和最早空洞复用；官方 `inode_test` 未修改。五轮交替 A/B 中位结果为：首项 0.259 → 0.257 μs/op（基本不变），末项 436.634 → 23.584 μs/op，未命中 438.509 → 23.645 μs/op；后两者约降低 94.6%，每次查找的缓存 acquire/release 从 1,664 次降至 52 次，模拟设备读写次数不变。

证据位于 `docs/logs/inode-lookup-test.log`、`optimization-inode-ab.log` 和 `optimization-inode-results.log`，设计边界见 `docs/optimization-04-directory-scan.md`。完整门禁日志为 `docs/logs/verify-all-directory-scan.log`。

## 11. Final 间歇性竞态修复（2026-11-29）

干净基线 `492da09` 的重复回归暴露两个与目录优化无关的竞态。其一是 VirtIO 完成中断在 used ring 回收结束后才 ACK，导致新完成可能被陈旧 ACK 清除；挂死时 `last_used_idx=30637`、`used->idx=30638` 而中断状态为 0。其二是多个 CPU 同时轮询 PL011 破坏性接收寄存器，导致重定向下一条命令出现伪字符。

修复将 VirtIO ACK 移到回收之前并加入屏障，将 UART 输入轮询限制到 CPU 0。新增 `repeat_final.py` 串行重复 Final 并逐轮检查 `USERTESTS/MMAPTEST/SHELL_IO/CONSOLE_EOF/FILESYSTEM_SMOKE` 五个成功标记。根因、GDB 证据、修复不变量和重复回归结果见 `docs/reliability-final-races.md`。

## 12. inode 分配滚动扫描优化（2026-11-29）

`inode_alloc()` 原先每次从 inode 1 开始扫描。新增 relaxed 原子 `alloc_hint`，以 `num_inodes` 为回绕哨兵，最多遍历全部 `num_inodes - 1` 个可分配项；分配成功后以扫描前旧值执行 CAS 推进，最后一次链接释放时在缓存事务中标记空闲后只降不升地发布该 inode 号。提示不是权威状态，过期只增加扫描。

inode 表块的 `cache->acquire()` 睡眠锁原本就在检查和占用项期间保持持有，因此没有增加全局分配锁。试验全局锁后，基线并发测试证明其冗余并移除；本轮是扫描优化，不是重复分配缺陷修复。官方 `inode_test` 未修改。

新增 `inode_alloc_test` 覆盖回绕、非连续集合精确复用、inode 清零，以及四线程连续 8 轮分配/释放/重分配。严格 UBSan 下官方与独立测试通过，最终实现重复并发 20 次 `failures=0`。五轮交替 A/B 中位结果：顺序分配 136.082 → 1.539 μs/op（降低 98.87%），尾部释放复用 281.714 → 6.128 μs/op（降低 97.82%），高占用表精确复用 139.176 → 93.961 μs/op（降低 32.49%）。设备读分别从 64,367/65,536/192 降为 127/0/127，写次数均不变。

证据位于 `docs/logs/inode-alloc-test.log`、`inode-official-test.log`、`inode-alloc-ubsan.log`、`inode-alloc-repeat.log`、`inode-alloc-ab.log` 与 `inode-full-gate-final.log`，设计边界见 `docs/optimization-05-inode-allocation.md`。完整门禁已纳入该测试和基准，并在最终干净 Ninja 构建前重建 libc specs 与启动镜像，避免依赖预生成文件。该轮 Lab1 三次均通过，`Usage` 分别为 1184、1185、1186；历史固定值不再作为每轮断言。Final 四项标记全部通过。

## 13. 缓存所有权交接优化（2026-11-29）

缓存获取和释放原先每轮进入全局自旋锁四次，后三次只维护 `acquired` 和 `users`。本轮把 `users` 改为所有者与等待者的 relaxed 原子计数，`acquired` 改为诊断状态，只保留查找或插入时的一次全局锁。计数增加仍在全局锁内，淘汰读取也在全局锁内；释放路径先清除诊断状态、再解锁、最后减少计数，保证等待者和解锁过程都不会暴露零引用窗口。

官方 `cache_test` 保持未修改。新增 `cache_handoff_test` 使用 8 线程、每线程 4,000 次获取和五倍淘汰阈值工作集，在持续淘汰中检查所有权、数据模式，并在结束后重读全部工作集。最终实现重复 20 次 `failures=0`；严格 UBSan 下官方 23 项、22 点掉电注入和 handoff 测试通过。

五轮交替 A/B 中位结果：单块事务 1.572 → 1.423 μs/op（降低 9.48%），十块事务 8.646 → 7.783 μs/op（降低 9.98%），热缓存查找 0.262 → 0.132 μs/op（降低 49.62%），设备读写次数均不变。后两轮主机噪声明显，且优化版在第 4 轮单块事务和第 5 轮十块事务慢于当轮基线，因此不宣称逐轮稳定提速。

证据位于 `docs/logs/cache-handoff-test.log`、`cache-handoff-repeat.log`、`cache-lock-ubsan.log`、`cache-lock-ab.log` 与 `cache-full-gate-final.log`，设计边界见 `docs/optimization-06-cache-handoff.md`。完整门禁已纳入该并发测试，Final 四项标记全部通过。

## 14. 内存 inode 哈希索引优化（2026-11-29）

`inode_get()` 通过 64 个哈希桶查找内存对象。最后一次 `put` 在表锁内完成引用归零和两条链表的摘除，释放表锁后才等待睡眠锁并检查磁盘链接数。课程 `inode_test` 与 `cache_test` 保留原始断言。

新增 `inode_index_test` 验证 8 线程同时获取同一未缓存 inode 时只创建一个对象，并在 511 个常驻 inode 上执行 8 × 20,000 次交错获取/释放。最终实现重复 20 次 `failures=0`；严格 UBSan 下索引测试、索引基准、官方 inode 八项和官方缓存 23 项全部通过。

五轮交替 A/B 中位结果：MRU 0.048 → 0.050 μs/op（增加 4.17%），尾部 1.903 → 0.063 μs/op（降低 96.69%），混合访问 0.884 → 0.070 μs/op（降低 92.08%），设备读写均为 0。MRU 回退来自额外哈希计算和桶链遍历，本轮明确保留该取舍，不宣称所有访问模式提速。

证据位于 `docs/logs/inode-index-test.log`、`inode-index-repeat.log`、`inode-index-ubsan.log`、`inode-index-ab.log` 与 `inode-index-full-gate-final.log`，设计边界见 `docs/optimization-07-inode-index.md`。完整门禁已纳入索引测试和基准；Lab1 三次 `Usage` 均为 1186，Final 四项标记全部通过。

## 15. inode 表块分组分配扫描（2026-11-29）

`inode_alloc()` 原为每个候选 inode 分别获取并释放 inode 表块缓存。本轮把连续候选按表块分组，块内只获取一次缓存，跨块时先释放旧块再获取下一块。任意时刻仍只持有一个表块锁，检查和占用仍在同一块锁内；滚动提示、完整回绕、磁盘格式和回收协议均不变。官方 `inode_test` 与 `cache_test` 未修改。

独立 `inode_alloc_test` 新增两张完整表块和最后一张部分表块的首尾槽边界顺序用例，原有非连续复用、清零和四线程并发测试继续执行。最终实现重复 20 次 `failures=0`；严格 UBSan 下独立测试、官方 inode 八项、官方缓存 23 项和分配基准全部通过。

以 `35e996d` 为基线五轮交替 A/B：顺序分配 1.493 → 1.543 μs/op（增加 3.35%），尾部释放复用 5.702 → 5.647 μs/op，高占用表精确复用 56.436 → 17.462 μs/op（降低 69.06%），设备读写次数均不变。优化版第 2 轮高占用扫描为 67.772 μs/op，慢于当轮基线 59.764 μs/op，因此不宣称逐轮稳定提速；顺序分配回退来自块边界判断，本轮只主张高占用扫描收益。

证据位于 `docs/logs/inode-alloc-scan-repeat.log`、`inode-alloc-scan-ubsan.log`、`inode-alloc-scan-ab.log` 与 `inode-alloc-scan-full-gate.log`，设计边界见 `docs/optimization-08-inode-alloc-scan.md`。最终完整串行门禁返回 0；Lab1 三次、Lab2、Lab3、官方缓存与 inode、独立优化测试均通过，干净重建后 Final 四项标记全部为 `OK`。

## 16. 块分配位图分组字扫描（2026-11-29）

`cache_alloc()` 原为每个候选 bit 分别获取并释放 bitmap 块缓存。本轮按 512 字节 bitmap 块分组，同一块只获取一次缓存；块内按 64-bit cell 检查空闲位，用 `__builtin_ctzll()` 选择首个空闲 bit。提示指向的首个候选保留原位图快速路径，避免常见 O(1) 分配承担字扫描固定开销。任意时刻仍只持有一个 bitmap 块锁，圆形顺序、`alloc_hint` CAS、WAL、checkpoint、恢复协议和磁盘格式均不变。官方 `cache_test` 与 `inode_test` 未修改。

独立 `cache_alloc_test` 新增 64-bit 字边界、bitmap 块边界和最后部分块用例，验证跨边界分配顺序与释放集合完全一致；原有回绕、非连续复用、清零和四线程并发测试继续执行。最终实现重复 20 次 `failures=0`；严格 UBSan 下独立测试、官方缓存 23 项、官方 inode 八项、22 点掉电注入和分配基准全部通过。

初始无快速路径实现的五轮 A/B 中，顺序分配和尾部复用分别回退 3.09% 和 4.07%，因此增加首 bit 快速路径。最终以 `c165194` 为基线五轮交替 A/B：顺序分配 1.495 → 1.416 μs/op（降低 5.28%），尾部释放复用 3.783 → 3.796 μs/op（增加 0.34%，基本不变），近满位图全表扫描 2230.455 → 12.870 μs/op（降低 99.42%，约 173.3 倍），三类设备读写次数均不变。全表扫描收益确定，尾部复用差异处于噪声范围，不宣称所有状态均获得相同倍率收益。

证据位于 `docs/logs/cache-alloc-scan-ab-initial.log`、`cache-alloc-scan-ab.log`、`cache-alloc-scan-repeat.log`、`cache-alloc-scan-ubsan.log`、`cache-alloc-scan-results.log` 与 `cache-alloc-scan-full-gate.log`，设计边界见 `docs/optimization-09-bitmap-word-scan.md`。完整门禁已纳入边界测试和三轮基准；最终 Lab1 三次 `Usage` 分别为 1186、1187、1186，Lab2、Lab3、官方与独立文件系统测试及干净重建后的 Final 四项标记均通过。

## 17. inode 写入元数据同步合并（2026-11-29）

`inode_map()` 原先在每次分配直接块、首次分配间接块或填充间接块项时立即同步 inode，`inode_write()` 随后又为文件大小增长同步一次。本轮让 `inode_map()` 只更新内存映射并通过 `modified` 报告变化，由 `inode_write()` 在返回前统一更新大小并最多同步一次 inode 表块。数据块、间接块、bitmap 和 inode 仍属于同一个 `OpContext`，提交前磁盘 inode 保持旧值；WAL、checkpoint、恢复协议、磁盘格式和锁顺序均未改变。官方 `inode_test` 与 `cache_test` 未修改。

新增 `inode_write_test` 覆盖一次事务写入 8 个数据块、提交前可见性、恰好一次 inode 元数据同步、首次间接块分配和相同大小覆盖零次 inode 同步。最终实现重复 20 次 `failures=0`；严格 UBSan 下独立测试、写入基准、官方 inode 八项、官方缓存 23 项和 22 点掉电注入全部通过。

以 `41742e9` 为基线五轮交替 A/B：新建 4 KiB 11.039 → 8.963 μs/op（降低 18.81%），间接块边界追加 3.5 KiB 13.139 → 10.934 μs/op（降低 16.78%），相同大小覆盖 5.839 → 5.340 μs/op。前两类路径的 inode 元数据同步分别从 17 次/操作和 9 次/操作降为 1 次/操作，三类设备读写次数均不变；覆盖路径操作计数不变，因此不将其时间差声明为优化收益。

证据位于 `docs/logs/inode-write-test.log`、`inode-write-repeat.log`、`inode-write-ubsan.log`、`inode-write-ab.log`、`inode-write-results.log` 与 `inode-write-full-gate.log`，设计边界见 `docs/optimization-10-inode-write-sync.md`。完整门禁已纳入独立测试和三轮基准；最终 Lab1 三次 `Usage` 分别为 1186、1186、1185，Lab2、Lab3、官方与独立文件系统测试及干净重建后的 Final 四项标记均通过。

## 18. 普通文件大块 I/O 修复（2026-11-29）

文件描述符层原为每次普通文件读写申请 `PAGE_SIZE` 缓冲，超过 `kalloc()` 的 `PAGE_SIZE / 2` 上限，导致非零请求返回 `-ENOMEM`。本轮改为一次调用只申请一个 2048 字节缓冲并分块复用；每个写块独立建立 `OpContext`，不合并事务、不改变缓存协议或 inode 锁。短读写、EOF、`O_APPEND`、部分复制失败计数和错误返回保持原语义。官方 `inode_test` 与 `cache_test` 未修改。

新增 `file_io_test` 使用严格分配器和真实文件/inode 层，覆盖 0 至 10000 字节的边界大小、EOF 短读、零长度操作、追加、首个及后续块复制失败、分配失败与失败后恢复，并检查每次非零操作只分配和释放一次受限缓冲。同一测试对 `7a8fc2f` 基线退出 1，恢复修复后通过；最终实现重复 20 次 `failures=0`，严格 UBSan 下还通过官方 inode 八项、缓存 23 项和 22 点掉电注入。

证据位于 `docs/logs/file-io-baseline-failure.log`、`file-io-test.log`、`file-io-repeat.log`、`file-io-ubsan.log` 与 `file-io-full-gate.log`，设计边界见 `docs/optimization-11-file-io-chunking.md`。`verify_all.sh` 已纳入 `file_io_test`，`scripts/file_io_repeat.sh` 可独立重复执行。本轮只声明功能正确性修复，不声明性能提升。

## 19. inode 清理按 bitmap 块批量释放（2026-11-30）

`inode_clear()` 原对最大文件的 141 个数据/间接块逐一调用 `cache_free()`，同一 bitmap 块被重复获取、快照同步和释放。本轮新增 `BlockCache.free_many()`，先收集到有界栈数组，再按 bitmap 块分组清位；每块只获取一次、确有变化时同步一次，所有分组完成后统一降低分配提示。无效块号、重复项、已经空闲块和 `ctx == NULL` 立即写语义保持不变，任意时刻仍最多持有一个 bitmap 块缓存；数据修改和 inode 元数据仍属于同一个 `OpContext`，WAL、checkpoint、恢复协议、磁盘格式和锁顺序均未改变。官方 `inode_test` 与 `cache_test` 未修改。

新增 `inode_clear_test` 覆盖最大 141 块、重复/无效块、幂等、2 块与最大文件立即清理、跨两个 bitmap 块和分配提示降低。最终实现重复 20 次 `failures=0`；严格 UBSan 下独立测试、清理基准、官方 inode 八项、缓存 23 项和 22 点掉电注入全部通过。

以 `d0e2bfd` 的独立基线树五轮交替 A/B：单块 2.148 → 2.130 μs/op（基本持平），12 个直接块 4.099 → 2.174 μs/op（降低 46.96%），最大文件 26.068 → 3.198 μs/op（降低 87.73%，约 8.15 倍）。后两类 `free()` 调用从 12/141 次降为一次 `free_many()`，事务设备读写次数不变；立即写测试中最大文件 bitmap 写从 141 次降为 1 次。

证据位于 `docs/logs/inode-clear-test.log`、`inode-clear-repeat.log`、`inode-clear-ubsan.log`、`inode-clear-ab.log`、`inode-clear-results.log` 与 `inode-clear-full-gate.log`，设计边界见 `docs/optimization-12-inode-clear-batch.md`。完整门禁已纳入独立测试和三轮基准；最终 Lab1 三次通过，Lab2、Lab3、官方与独立文件系统测试及干净重建后的 Final 四项标记均通过。

## 20. 单次 inode I/O 保留间接块映射（2026-11-30）

`inode_map()` 原对每个间接数据块分别获取并释放同一间接块。本轮增加可选保留指针，由单次 `inode_read()` 或 `inode_write()` 持有一个间接块映射直到调用结束；目录扫描仍使用一次性路径。稀疏洞、EOF、零长度和异常路径均释放所有权，写路径在 inode 元数据同步前释放间接块以维持原锁顺序。事务、WAL、checkpoint、恢复协议、磁盘格式和官方测试均未改变。

新增 `inode_map_test` 覆盖完整 140 块内容、12 个直接块、128 个间接块、非对齐边界、8 块覆盖写、首次间接追加、稀疏洞、EOF、零长度和两个 inode 并发读写。128 间接块读取的间接块 acquire 从 128 次降为 1 次，总 acquire/release 从 256 次降为 129 次；8 块覆盖写从 8 次降为 1 次。最终实现重复 20 次 `failures=0`，严格 UBSan 下独立测试、基准、官方 inode 八项、缓存 23 项和 22 点掉电注入全部通过。

以 `2c41838` 的独立基线树五轮交替 A/B：12 直接块 1.708 → 1.700 μs/op，单间接块 0.284 → 0.294 μs/op，128 间接块 71.660 → 53.291 μs/op，完整 140 块 76.096 → 59.200 μs/op，8 块覆盖写 7.912 → 7.171 μs/op。后三类分别降低 25.63%、22.20% 和 9.37%；单间接块增加 3.52%，绝对差 0.010 μs/op。完整文件读取设备读从 70,000 增至 70,500 次，即每操作多 1 次，来自间接块长期占用缓存槽；其余负载设备读写次数不变。

证据位于 `docs/logs/inode-map-test.log`、`inode-map-repeat.log`、`inode-map-ubsan.log`、`inode-map-ab.log`、`inode-map-results.log` 与 `inode-map-full-gate.log`，设计边界见 `docs/optimization-13-inode-map-retention.md`。完整门禁已纳入独立测试和三轮基准；最终 Lab1 三次通过，Lab2、Lab3、官方与独立文件系统测试及干净重建后的 Final 四项标记均通过。

## 21. 有界缓存事务对象池（2026-11-30）

`begin_op()` 与首次块同步原先分别分配 `CacheOp` 和 `LogRecord`，退休后释放。本轮为两类对象增加最多 32/128 个的有界空闲链表，由现有缓存全局锁保护；只复用已经脱离事务队列且快照全部持久化或被覆盖的对象，池满时仍正常释放。WAL、checkpoint、恢复、锁顺序、磁盘格式和官方测试不变；分配失败路径先释放缓存锁再 panic。

新增 `cache_pool_test` 直接替换分配器计数，验证 1,000 次顺序事务预热后零堆分配、八线程并发事务零分配、池容量与第二波溢出不增长、事务对象和日志记录两类分配失败后可恢复。最终重复 20 次全部通过，严格 UBSan 下独立测试、22 点掉电注入、inode 八项和基准通过，官方缓存测试 23/23。

以 `a1dd941` 为基线，相同 `-O2` 构建交替九轮：单块 1.589 → 1.593 μs/op（基本持平），十块 8.520 → 8.326 μs/op（降低 2.28%），热查找 0.141 → 0.140 μs/op（基本持平），设备读写次数不变。默认 UBSan 构建的五轮单块/十块分别增加 4.01%/1.42%，因此不宣称单块路径或所有环境提速。证据位于 `docs/logs/cache-pool-test.log`、`cache-pool-repeat.log`、`cache-pool-ubsan.log`、`cache-pool-official-cache-test.log`、`cache-pool-ab-sanitized.log`、`cache-pool-ab-sanitized-summary.log`、`cache-pool-ab.log`、`cache-pool-ab-summary.log` 与 `cache-pool-full-gate.log`，设计边界见 `docs/optimization-14-cache-object-pool.md`。

## 22. 目录扫描保留间接块映射（2026-11-30）

`directory_lookup()` 原对每个间接目录数据块分别获取并释放同一 inode 间接映射块。本轮把该指针保留在单次查找调用内，首次进入间接区域时获取，后续数据块复用；命中、未命中和所有退出路径均成对释放。所有权不跨越目录 inode 锁，锁顺序、稀疏洞扫描、重复名拒绝、最早空洞复用、事务和磁盘格式均不变，官方 `inode_test` 未修改。

新增 `inode_directory_test` 直接计数缓存所有权：12 个直接块末项/未命中保持 12 次获取且不接触间接块；140 块目录首项 1 次、首个间接项 14 次、末项/未命中 141 次，间接块只获取 1 次。稀疏目录覆盖洞后命中、洞后重复名拒绝和最早空洞复用，所有路径检查 acquire/release 平衡。最终重复 20 次全部通过；严格 UBSan 下独立测试、既有目录和映射测试、官方 inode 八项、普通文件 I/O、22 点掉电注入、官方缓存 23 项和基准全部通过。

以 `cb68e07` 为基线交替九轮：32 块目录末项/未命中 20.962/20.543 → 18.089/17.887 μs/op（降低 13.71%/12.93%），140 块目录 96.296/95.141 → 75.759/75.964 μs/op（降低 21.33%/20.16%）；直接目录和首项基本持平。140 块完整扫描总获取从 804,000 降至 423,000，间接块获取从 384,000 降至 3,000。保留间接块多占一个缓存槽，间接目录完整扫描每操作增加一次模拟设备读，写次数不变；首轮优化版存在慢样本，因此不宣称逐轮稳定提速或设备 I/O 改善。

证据位于 `docs/logs/inode-directory-test.log`、`inode-directory-repeat.log`、`inode-directory-ubsan.log`、`inode-directory-ab.log`、`inode-directory-ab-summary.log`、`inode-directory-results.log` 与 `inode-directory-full-gate.log`，设计取舍见 `docs/optimization-15-directory-map-retention.md`。完整门禁已纳入独立测试和三轮基准，Lab1 三次、Lab2、Lab3、官方与独立文件系统测试及干净重建后的 Final 四项标记均通过。

## 23. 文件表有界空闲栈（2026-11-30）

`file_alloc()` 原先在 `ftable.lock` 下从槽位 0 线性扫描 65,536 项文件表，前部槽位被长期占用时仍要重复检查整个前缀。本轮复用退休 `File` 联合体保存 `next_free`，在 `ftable` 中只增加一个同锁保护的 LIFO 空闲栈头；初始化时正向链接全部槽位，分配只弹栈，最后关闭在保存 inode/pipe 清理对象后压栈。`File` 对象大小不变，没有新增堆分配、锁或锁顺序，耗尽仍返回 `NULL`，也不保证最小索引。

新增 `file_table_test` 覆盖全部 65,536 项耗尽、字段重置、LIFO、`file_dup()` 延迟发布、三种交错步长的完整排空，以及 8 线程共 40,000 次分配无重复活动指针；压力后再次排空全部槽位，确认没有丢失或重复节点。同一测试在 `c97d1f1` 基线树上按预期失败，最终实现重复 20 次全部通过。严格 UBSan 下独立测试、普通文件 I/O、官方 inode 八项、缓存 23 项、22 点掉电注入和缓存交接测试全部通过。

以 `c97d1f1` 为基线交替九轮：单槽稳态 0.088 → 0.085 μs/op（降低 3.41%，噪声范围）；保留前 32,768/65,535 个槽位时，尾部回收分别从 32.270/64.639 μs/op 降至 0.085/0.084 μs/op（降低 99.74%/99.87%）。尾部收益来自确定性前缀扫描消除；该 Mock `-O1 + UBSan` 基准不涉及块设备，不宣称磁盘 I/O 改善或单槽稳态显著提速。

证据位于 `docs/logs/file-table-baseline-test.log`、`file-table-test.log`、`file-table-repeat.log`、`file-table-ubsan.log`、`file-table-ab.log`、`file-table-ab-summary.log`、`file-table-results.log` 与 `file-table-full-gate.log`，设计边界见 `docs/optimization-16-file-table-freelist.md`。完整门禁已纳入独立测试和三轮基准，Lab1 三次、Lab2、Lab3、官方与独立文件系统测试及干净重建后的 Final 四项标记均通过。

## 24. 目录名称固定槽内联比较（2026-11-30）

`directory_lookup()` 原对每个块内目录项调用跨翻译单元的 `strncmp()`。本轮在 `inode.c` 内增加固定 14 字节槽比较，保持 early-NUL、NUL 后残留忽略和完整长度无终止符语义；`nm -u` 确认优化后的 `inode.c.o` 不再引用 `strncmp`。目录格式、扫描顺序、锁、稀疏洞和重复名规则不变，官方测试未修改。

新增原始槽测试覆盖完整 14 字节无 NUL、末字节差异、NUL 终止前缀、空名称、NUL 后非零残留、公共前缀和早期不匹配。基线与优化版均通过，最终实现严格 UBSan 重复 20 次通过；扩展 UBSan 还覆盖目录映射、官方 inode/cache、普通文件 I/O、22 点掉电注入、内存 inode 索引、文件表和缓存交接。

以 `a02f78b` 导出的基线交替九轮：12 块目录末项/未命中 2.041/1.963 → 1.634/1.299 μs/op（降低 19.94%/33.83%），32 块目录 14.763/14.495 → 13.726/12.893（降低 7.02%/11.05%），140 块目录 62.470/61.818 → 56.432/54.878（降低 9.67%/11.23%）。首项绝对差不超过 0.003 μs/op，处于噪声范围；缓存所有权与模拟设备读写次数均不变。优化版个别样本仍慢于当轮基线，不宣称逐轮稳定提速。

证据位于 `docs/logs/inode-directory-name-ab.log`、`inode-directory-name-ab-summary.log`、`inode-directory-name-repeat.log`、`inode-directory-name-ubsan.log` 与 `inode-directory-name-full-gate.log`，设计边界见 `docs/optimization-17-directory-name-compare.md`。

## 25. 单次原子自旋锁获取实验（未采用，2026-11-30）

`try_acquire_spinlock()` 原先普通读取 `locked` 后再执行 acquire test-and-set。预读不能完成互斥，但能在锁已持有时快速拒绝。候选删除预读，由同一次原子交换完成测试和占用；锁布局、获取/释放顺序和忙等接口不变，AArch64 头文件未修改。

文件系统 Mock 锁不调用真实函数，因此新增原生测试直接编译 `src/common/spinlock.c`。仅在原生输出目录遮蔽 AArch64 头，用 `pause` 和宿主机 `sched_yield()` 适配等待；基线与候选使用相同 `-O2`、严格警告和 UBSan。基础状态、8 线程互斥及 10,000 次跨线程交接均通过，各重复 20 次。

九轮交替 A/B 中，稳态获取/释放从 2.282 变为 2.281 ns/op（降低 0.04%，噪声范围），已持锁失败从 1.142 增至 1.768 ns/op（增加 54.82%），8 线程竞争从 8.030 降至 6.214 ns/op（降低 22.62%）但波动明显。因稳态无收益且失败路径回退，候选已撤回，最终保留基线实现；该结果是 WSL x86-64 微基准，不代表 QEMU 端到端性能。x86-64 反汇编确认候选普通预读和分支消失，AArch64 交叉编译通过。

证据位于 `docs/logs/spinlock-baseline-repeat.log`、`spinlock-repeat.log`、`spinlock-ab.log`、`spinlock-ab-summary.log`、`spinlock-asm.log`、`spinlock-test.log` 与 `spinlock-full-gate.log`，取舍见 `docs/optimization-18-spinlock-atomic-acquire.md`。完整门禁保留真实 C 文件的原生正确性检查，避免 Mock 锁掩盖该路径。

## 26. 目录名称长度候选实验（未采用，2026-12-01）

候选在一次 `directory_lookup()` 开始时扫描查询名槽，得到至多 14 字节的有效长度；逐项比较只检查该前缀及目录项对应位置的 NUL。对 full-14 无 NUL、空名称、NUL 后残留和早期不匹配，逻辑与当前固定长度比较等价。新增测试特意用目录项 `pre\0...` 查询 `pref`，确认目录项提前终止时不会被误判为相等。

在 WSL 原生的独立基线/候选树执行九轮交替目录基准，缓存 acquire/release、间接映射获取和设备 I/O 完全一致。结果不一致且幅度小：末项中位约降低 0.5–4%，未命中增加约 0.4–2.8%，首项约有 ±2% 变化；均未达到可确信的一致收益。因此撤回查询长度候选，正式 `inode.c` 保持基线比较代码，仅保留边界测试。基线与候选目录测试各完成 20 次严格 UBSan 重复，最终源码的完整串行门禁通过（Lab1 三轮 Usage 均 1186；Lab2、Lab3 和 Final 四标记通过）。

证据位于 `docs/logs/inode-directory-name-length-ab.log`、`inode-directory-name-length-ab-summary.log`、`inode-directory-name-length-baseline-repeat.log`、`inode-directory-name-length-candidate-repeat.log`、`inode-directory-name-length-test.log` 与 `inode-directory-name-length-full-gate.log`；分析见 `docs/optimization-19-directory-name-length.md`。
