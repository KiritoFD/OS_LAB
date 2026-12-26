# 实验验证工具

所有 QEMU 回归都从仓库根目录的 `build` 目录运行，依赖其中的 `src/kernel8.elf` 与 `boot/sd.img`。raw 镜像同一时间只能由一个 QEMU 实例访问，脚本必须串行执行。

## Final 定向检查

[当前验证记录](../FINAL-VALIDATION.md)给出两种构建、主机故障注入和三种 CPU 配置的命令。默认设置 `QTEST_DISABLE_PRESSURE=1`，进程用例调用 `proctest --functional`，跳过 PID 压力循环。传统 `verify_all.sh` 另有并发与基准负载，不能拿它代替定向检查。

`qtests.py` 把 `QTEST_IMAGE` 当作只读来源。独立运行自动复制；由 `repeat_final.py` 管理时，先核对私有副本起始哈希，拒绝硬链接、符号链接、历史日志目录和不连续的复用镜像。每次运行结束再次检查源镜像。官方镜像没有 `rm`，只随私有镜像回收文件；扩展镜像会读回检查删除结果。

`sync_reboot.py` 在私有副本中跨目录覆盖文件，分别同步两个 inode，保留随后未同步的修改，在进程尚未解除映射时停机。第二次启动检查名称、内容与 EOF，保存两个阶段的原始日志。输出目录需为新路径。

## 工具索引

- `verify_all.sh`：完整串行门禁。依次运行 Lab1 三次、Lab2、Lab3、干净 Mock 构建下的 Lab5 `cache_test`、Lab6 `inode_test`、目录块扫描与名称固定槽语义测试、目录间接块映射保留测试、块分配正确性测试、inode 分配正确性测试、内存 inode 索引并发测试、inode 写入同步合并测试、普通文件大块 I/O 测试、文件表空闲栈正确性与并发测试、inode 清理批量释放测试、间接块映射保留测试、缓存事务对象池测试、缓存崩溃注入、缓存所有权交接压力测试和性能基准，最后重建镜像并执行 Final QEMU 回归。
- `lab_gates.py`：运行指定 Lab 的 QEMU 门禁，解析原始输出并保存日志。
- `qtests.py`：Final 集成回归。等待 shell 提示符，验证 Exec 环境字符串，再运行 `usertests`、`mmaptest`、注册扩展 families、重定向、多级管道、退格、Ctrl-U 和 Ctrl-D。主 guest 结束后，另外复制私有 raw image 执行 `mmaptest --msync-reboot-prepare`，host 在 `msync(MS_SYNC)` 返回后强制停止 QEMU，再启动同一份镜像执行 `--msync-reboot-check`；只有检查持久字节成功才输出 `MSYNC_REBOOT: OK`。
- `repeat_final.py`：串行重复执行 Final 回归，保存每轮日志并检查 8 个基础 marker 和 12 个扩展 family marker；每轮也要求 `MSYNC_REBOOT: OK`。用于验证间歇性竞态修复，不能与交互 QEMU 并行运行。
- `compare_upstream.py`：用固定 upstream Final commit/blob SHA 比较原始 `usertests`、`mmaptest` 和构建注册；快照位于 `docs/tools/upstream/final/`。
- `qtest_protocol.py` / `qtest_harness_selftest.py`：共享的 guest case/status/fatal-output 协议及 echo-only、marker 缺失、失败状态、超时、异常 QEMU 错误负例。
- `final-test-cases.json`：扩展 family、冻结 ABI 布局和明确阻塞项目的机器可读注册表。
- `image_capacity_test.py`：用真实 host `mkfs` 覆盖官方镜像可容纳、官方镜像超额拒绝、单文件上限及扩展镜像可容纳；每次 image generation 也运行容量预检。
- `verify_mock_evidence.py`：为 release profile 核对 host Mock 官方 cache/inode 与 22 点 crash-cut 日志，不把这些结果标为 guest PASS。
- `g06_crash_qemu.py --operation rename|rename-file`：对私有 raw images 在每个已完成 WAL block write 后杀死 QEMU，分别验证跨目录目录移动和跨目录普通文件覆盖只能恢复为完整 OLD/NEW namespace；再次写入并第三次启动校验恢复后的 filesystem。输出 WAL home-block distinct count 与 `OP_MAX_NUM_BLOCKS` 对照；其余形态分别通过 `rename-indirect`、`rename-empty` 和 `namespace-create/unlink/link/truncate` 选择。
- `scripts/verify-final.sh --profile quick|full|release`：分层验证入口；stress profile 被拒绝。Windows 用 `scripts/verify-final-wsl.ps1`，所有构建和 QEMU 均在唯一 WSL `/tmp/os-lab-final-verify/<run-id>` 下运行。
- `scripts/pressure_qemu.py`：混合压力 driver 保留在仓库中；当前验证入口不会调用它，G10 按用户要求保持 NOT RUN。
- `render_log.py`：把真实日志渲染为终端风格 PNG，可用 `--head` 或 `--tail` 选择片段。
- `md2pdf.py`：把 Markdown 报告转换为分页 PDF；需要在具备 WeasyPrint 及其系统依赖的 WSL 环境中运行。

## 用法

在 WSL 原生工作副本的 `os-kernel/` 目录执行：

```bash
cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0
cmake --build build --target libc -j4
cmake --build build --target image -j4
# 以下传统全量命令含额外并发测试，仅供单独使用
bash docs/tools/verify_all.sh "$PWD"
```

单独运行官方 Final 回归（已构建 official image）：

```bash
cd build
QTEST_EXTENSIONS=0 python3 ../docs/tools/qtests.py
```

在 WSL 原生源码目录运行 A5 quick profile。它会执行交付审计、upstream
快照比较、门禁负例、image capacity tests、扩展 image AArch64 构建、内核和 raw image 构建；若
image 构建失败，明确 BLOCKED 且不会启动 QEMU：

```bash
./scripts/verify-final.sh --profile quick --cpus 4
```

Windows PowerShell 入口把源码复制到 WSL 原生 `/tmp`，并只把新生成的
`docs/logs/final-verify/` 证据复制回来：

```powershell
./scripts/verify-final-wsl.ps1 -Profile quick -Cpus 4
./scripts/verify-final-wsl.ps1 -Profile release -Runs 30 -ReuseRuns 10
```

`repeat_final.py` 默认每轮从源镜像复制独立 raw image；`--persistent` 创建
一份私有镜像供重复 guest 启动，检查真实文件跨启动保留，并记录每轮镜像
前后 SHA-256、QEMU 版本、CPU、commit 和退出状态。常规 `verify.sh` 使用
原始 1000-block 镜像；`verify-final.sh` 的扩展 profile 使用独立的
`build-final-release/final-extended/boot/sd.img`（4096 filesystem blocks）。QEMU/guest
profile 需先生成可启动 image；profile 输出不会将缺镜像标成 PASS。

扩展 Final 镜像重复运行 30 轮并保存独立镜像、逐轮 host/guest 证据：

```bash
OS_BUILD=build/final-extended \
QTEST_BASE_IMAGE=build/final-extended/boot/sd.img \
QTEST_EXTENSIONS=1 \
python3 docs/tools/repeat_final.py --runs 30 --cpus 4
```

正式 Windows/WSL release 流程使用
`./scripts/verify-final-wsl.ps1 -Profile release`; 它构建扩展 image、运行
1/2/4 CPU 子集、30 轮独立 image 和 10 轮私有 image persistence。release
profile 不运行压力测试；stress profile 被拒绝，G10 保持 NOT RUN。

生成报告 PDF：

```bash
python3 docs/tools/md2pdf.py docs/24300240055-final.md
```

正式结论以保存的原始日志、回归汇总和报告截图为准，不以脚本退出码或 shell 提示符单独代替功能验证。

## 工程入口与优化测试

推荐从仓库根目录使用统一入口：

```bash
./scripts/setup-wsl.sh          # 只检查环境
./scripts/setup-wsl.sh --install
./scripts/build.sh              # 构建 libc、内核、用户程序和镜像
./scripts/run.sh                # flock 保护下串行启动 QEMU
./scripts/verify.sh             # 等价于完整 verify_all.sh
```

`BUILD_DIR` 和 `JOBS` 可覆盖构建目录与并行度。不要在 `/mnt/*` 上构建或运行 QEMU。Dockerfile 只负责提供构建工具。

发布前运行 `python3 scripts/audit.py`：检查必需工程文件、报告与日志、Markdown 本地链接，并扫描第一方文本中的私钥、URL 内嵌凭证和常见令牌。扫描只输出文件和行号，不输出匹配内容。

`verify_all.sh` 除官方课程测试外还构建并执行：

- `cache_crash_test`：十块事务共 22 次设备写，在每个写入点注入掉电；按恢复前日志头判断应恢复完整旧值或完整新值。
- `cache_bench`：20,000 次单块事务、5,000 次十块事务和 300,000 次热缓存获取；输出耗时、us/op 与模拟设备读写次数。
- `cache_alloc_test`：验证回绕后的精确块集合复用、64-bit 字与 bitmap 块边界、最后部分块，以及四线程并发分配、释放、重分配连续 12 轮无重复。
- `cache_alloc_scan_bench`：测量 1024 次顺序分配、512 轮尾部释放复用，以及只有最后一个有效 bit 空闲时的 128 轮全表扫描；记录模拟设备读写次数。
- `cache_handoff_test`：8 线程各获取 4,000 次，工作集为淘汰阈值的 5 倍；在持续淘汰中检查块号、数据、诊断状态和用户计数，结束后重读全部工作集，验证所有者、等待者与淘汰器交接期间不会被提前释放。
- `cache_pool_test`：替换 `kalloc/kfree` 计数，验证顺序事务预热后零分配、八线程并发复用、32/128 对象池上限、溢出波次不增长，以及事务对象和日志记录分配失败后的恢复；不修改官方测试。
- `cache_alloc_bench`：测量 1024 次顺序分配、512 轮尾部释放复用，以及只有末块空闲时的 2000 轮分配/释放。
- `inode_lookup_test`：验证 300 项目录的全部查找、未命中、直接/间接块边界、删除空洞、空洞后的重复名拒绝和最早空洞复用；另以原始目录槽覆盖 14 字节无 NUL、空名称、NUL 后残留、公共前缀和早期不匹配。官方 `inode_test` 未修改。
- `inode_lookup_bench`：在 1024 项目录上测量首项、末项和未命中查找，并通过包装缓存 acquire/release 统计锁操作。
- `inode_alloc_test`：验证回绕哨兵、非连续空闲集合的精确复用、inode 清零、表块首尾槽与部分表块边界顺序，以及四线程连续 8 轮分配/释放/重分配无重复；官方 `inode_test` 未修改。
- `inode_alloc_bench`：测量 1022 次顺序分配、512 轮尾部释放复用和高占用表三轮精确复用，并记录模拟设备读写次数。
- `inode_index_test`：验证 8 线程同时获取同一未缓存 inode 时只创建一个对象，并在 511 个常驻 inode 上交错获取/释放；官方 `inode_test` 未修改。
- `inode_index_bench`：将 1023 个有效 inode 全部常驻，测量 MRU、尾部和确定性混合查找，并记录模拟设备读写次数。
- `file_io_test`：用严格 2 KiB 上限分配器执行真实文件/inode 层，验证 0–10000 字节边界、跨块、短读、EOF、`O_APPEND`、复制/分配失败与部分成功计数，并检查每次非零调用只分配和释放一次受限缓冲；官方测试未修改。
- `inode_write_test`：验证 8 块新建写入提交前磁盘 inode 不变、恰好一次 inode 元数据同步、首次间接块分配和相同大小覆盖零次 inode 同步；官方 `inode_test` 未修改。
- `inode_write_bench`：测量新建 4 KiB、间接块边界追加 3.5 KiB 和相同大小覆盖 4 KiB，统计 acquire/release、inode sync 与模拟设备读写次数。
- `inode_clear_test`：验证最大 141 块批量释放、重复/无效块、重复清理幂等、2 块与最大文件立即写、跨 bitmap 块和分配提示降低；官方 `inode_test` 未修改。
- `inode_clear_bench`：测量单块、12 个直接块和最大文件清理，每轮计时外恢复文件，统计 acquire/release、sync、free/free_many 与模拟设备读写次数。
- `inode_map_test`：验证直接/间接块读取、完整 140 块内容、非对齐边界、8 块覆盖写、首次间接追加、稀疏洞、EOF、零长度和两个 inode 并发读写；官方 `inode_test` 未修改。
- `inode_map_bench`：测量 12 直接块、单间接块、128 间接块、完整 140 块读取和 8 块间接覆盖写，分别统计间接块 acquire、总 acquire/release、sync 与模拟设备读写次数。
- `file_table_test`：验证 65,536 槽耗尽、LIFO 回收复用、状态清零、`dup` 延迟回收、交错关闭后完整重分配无丢失/重复，以及八线程 40,000 次并发分配和压力后全容量检查；官方测试未修改。
- `file_table_bench`：测量单槽稳态回收、前部保留 32,768 槽和 65,535 槽时的尾部回收分配；旧线性扫描与新空闲栈使用相同编译选项。
- `inode_directory_test`：验证 12/140 块目录首项、间接边界、末项与未命中的精确获取次数，稀疏直接/间接洞、洞后重复名拒绝、最早空洞复用，以及查找/插入/删除的 acquire/release 平衡；官方 `inode_test` 未修改。
- `inode_directory_bench`：测量 12、32、140 块目录的首项、末项和未命中查找，统计总 acquire/release、间接块 acquire 与模拟设备读写次数。
- `scripts/inode_index_ab.sh`：接收基线根目录和优化根目录，交替运行五轮索引基准，偶数轮反转顺序。
- `scripts/inode_alloc_scan_ab.sh`：接收基线根目录和优化根目录，交替运行五轮 inode 分配基准，偶数轮反转顺序。
- `scripts/cache_alloc_scan_ab.sh`：接收基线根目录和优化根目录，交替运行五轮块分配位图扫描基准，偶数轮反转顺序。
- `scripts/cache_alloc_scan_repeat.sh`：重复运行块分配正确性测试，默认 20 次，并在任何失败时立即退出。
- `scripts/inode_write_ab.sh`：接收基线根目录和优化根目录，交替运行五轮 inode 写入基准，偶数轮反转顺序。
- `scripts/inode_write_repeat.sh`：重复运行 inode 写入正确性测试，默认 20 次，并在任何失败时立即退出。
- `scripts/file_io_repeat.sh`：重复运行普通文件大块 I/O 正确性测试，默认 20 次，并在任何失败时立即退出。
- `scripts/inode_clear_ab.sh`：接收基线和优化二进制，交替运行五轮清理基准，偶数轮反转顺序。
- `scripts/inode_clear_repeat.sh`：在严格 UBSan 环境下重复运行 inode 清理正确性测试，默认 20 次，并在任何失败时立即退出。
- `scripts/inode_map_ab.sh`：接收基线和优化二进制，交替运行五轮间接块映射基准，偶数轮反转顺序。
- `scripts/inode_map_repeat.sh`：在严格 UBSan 环境下重复运行 inode 映射正确性测试，默认 20 次，并在任何失败时立即退出。
- `scripts/cache_pool_ab.sh`：接收基线和优化二进制，交替运行指定轮数缓存基准，偶数轮反转顺序。
- `scripts/cache_pool_repeat.sh`：在严格 UBSan 环境下重复运行事务对象池测试，默认 20 次。
- `scripts/cache_pool_ubsan.sh`：运行池测试、22 点掉电注入、inode 官方测试和缓存基准，并写入严格 UBSan 汇总。
- `scripts/cache_pool_analyze.py`：解析 A/B 日志，检查每类样本数量一致，输出中位数、变化和各类设备读写集合；`--inspect` 可检查官方缓存测试标记。
- `scripts/inode_directory_ab.sh`：接收基线和优化二进制，默认交替运行九轮目录基准，偶数轮反转顺序。
- `scripts/inode_directory_repeat.sh`：在严格 UBSan 环境下重复运行目录映射正确性测试，默认 20 次，并在任何失败时立即退出。
- `scripts/inode_directory_ubsan.sh`：运行目录测试、既有目录和映射测试、官方 inode/cache 测试、普通文件 I/O、22 点掉电注入和目录基准，写入严格 UBSan 汇总。
- `scripts/inode_directory_analyze.py`：解析九类目录工作负载，检查样本数量，输出中位数、变化、所有权计数和模拟设备读写集合。
- `scripts/file_table_ab.sh`：接收基线和优化二进制，默认交替运行九轮文件表基准，偶数轮反转顺序。
- `scripts/file_table_repeat.sh`：在严格 UBSan 环境下重复运行文件表正确性与并发测试，默认 20 次，失败立即退出。
- `scripts/file_table_ubsan.sh`：运行文件表测试、普通文件 I/O、官方 inode/cache、22 点掉电注入、缓存交接和文件表基准。
- `scripts/file_table_analyze.py`：解析三类文件表工作负载，检查样本与操作次数，输出九轮中位数和变化。
- `scripts/spinlock_build.sh`：接收源码树和输出目录，用相同 `-O2` 与严格 UBSan 编译真实 `common/spinlock.c`；仅在输出目录遮蔽 AArch64 头，不修改内核架构头。
- `scripts/spinlock_repeat.sh`：对真实自旋锁二进制重复基础状态、8 线程互斥和跨线程交接检查，默认 20 次。
- `scripts/spinlock_ab.sh`：默认交替九轮运行真实自旋锁正确性、稳态、已持锁失败和竞争基准，偶数轮反转顺序。
- `scripts/spinlock_analyze.py`：检查九对样本和操作次数，输出三类中位延迟与变化；不把波动样本解释为逐轮稳定加速。
- 目录名称长度候选实验不改变最终实现。其九轮 A/B、严格 UBSan 重复和完整串行门禁原始输出保存在 `docs/logs/inode-directory-name-length-*`，完整判读见 `docs/optimization-19-directory-name-length.md`；候选已撤回，最终保留 early-NUL 测试。
- `scripts/slab_selector_ab.py`：默认五轮交替运行 loop/CLZ slab selector gate，严格串行启动 QEMU，等待 selector 全尺寸等价和 PASS 标记后写入各轮原始输出。汇总见 `scripts/slab_selector_analyze.py`；CLZ 未显示一致的分配路径收益，最终 allocator 保留循环实现。

原始证据分别为 `docs/logs/cache-crash-injection.log`、`cache-alloc-test.log`、`cache-handoff-test.log`、`inode-lookup-test.log`、`inode-alloc-test.log`、`inode-index-test.log` 与 `docs/logs/optimization-cache-results.log`、`optimization-inode-results.log`。A/B 对比从基线提交 `516069e` 和优化版分别构建同参数二进制，在原生 WSL 文件系统交替运行五轮，结果见 `docs/logs/optimization-ab.log`；热查找有噪声，不单独宣称显著提速。块分配 A/B 使用 `85eaf6a` 的 `cache.c` 作为基线，原始结果见 `docs/logs/optimization-alloc-ab.log`。目录 A/B 使用本轮修改前的 `inode.c` 构建基线，与优化版交替运行五轮，原始结果见 `docs/logs/optimization-inode-ab.log`，三轮门禁基准见 `docs/logs/optimization-inode-results.log`。inode 分配 A/B 使用 `2a5959c` 的 `inode.c` 作为基线，原始结果见 `docs/logs/inode-alloc-ab.log`，三轮门禁基准同样汇总于 `optimization-inode-results.log`。缓存交接 A/B 使用 `cd14392` 的 `cache.c` 作为基线，与优化版交替运行五轮，原始结果见 `docs/logs/cache-lock-ab.log`；重复并发测试见 `cache-handoff-repeat.log`，严格 UBSan 见 `cache-lock-ubsan.log`，完整门禁见 `cache-full-gate-final.log`。内存 inode 索引 A/B 使用 `4a50e9b` 的 `inode.c` 作为基线，原始结果见 `docs/logs/inode-index-ab.log`，重复并发测试见 `inode-index-repeat.log`，严格 UBSan 见 `inode-index-ubsan.log`，完整门禁见 `inode-index-full-gate-final.log`；MRU 回退与尾部、混合收益均在优化记录 07 中明确区分。inode 表块分组扫描 A/B 使用 `35e996d` 的 `inode.c` 作为基线，原始结果见 `docs/logs/inode-alloc-scan-ab.log`，边界与并发重复见 `inode-alloc-scan-repeat.log`，严格 UBSan 见 `inode-alloc-scan-ubsan.log`，完整门禁见 `inode-alloc-scan-full-gate.log`。块分配位图分组字扫描 A/B 使用 `c165194` 的 `cache.c` 作为基线，初始无快速路径回归见 `docs/logs/cache-alloc-scan-ab-initial.log`，最终五轮结果见 `cache-alloc-scan-ab.log`，20 次重复见 `cache-alloc-scan-repeat.log`，严格 UBSan 见 `cache-alloc-scan-ubsan.log`，三轮门禁基准见 `cache-alloc-scan-results.log`，完整门禁见 `cache-alloc-scan-full-gate.log`。inode 写入同步合并 A/B 使用 `41742e9` 的 `inode.c` 作为基线，五轮结果见 `docs/logs/inode-write-ab.log`，20 次重复见 `inode-write-repeat.log`，严格 UBSan 见 `inode-write-ubsan.log`，三轮门禁基准见 `inode-write-results.log`，完整门禁见 `inode-write-full-gate.log`；相同大小覆盖路径的操作计数不变，其时间差不作收益声明。

Final 间歇性失败的 GDB 证据、VirtIO ACK 顺序修复、UART 单 CPU 轮询修复和重复回归方法见 [可靠性记录](../reliability-final-races.md)。

inode 清理批量释放以 `d0e2bfd` 的独立基线树与优化版交替运行五轮，原始结果见 `docs/logs/inode-clear-ab.log`，20 次严格 UBSan 重复见 `inode-clear-repeat.log`，官方测试、掉电注入和基准汇总见 `inode-clear-ubsan.log`，三轮门禁基准见 `inode-clear-results.log`，完整门禁见 `inode-clear-full-gate.log`。单块对照基本持平；12 个直接块和最大文件中位耗时分别降低 46.96% 和 87.73%，事务设备读写次数不变。

inode 间接块映射保留以 `2c41838` 的独立基线树与优化版交替运行五轮，原始结果见 `docs/logs/inode-map-ab.log`，20 次严格 UBSan 重复见 `inode-map-repeat.log`，官方测试、掉电注入和基准汇总见 `inode-map-ubsan.log`，三轮门禁基准见 `inode-map-results.log`，完整门禁见 `inode-map-full-gate.log`。128 间接块读取、完整文件读取和 8 块覆盖写分别降低 25.63%、22.20% 和 9.37%；完整文件读取每操作增加一次设备读，单间接块增加 3.52%，两项取舍均已记录。

缓存事务对象池以 `a1dd941` 为基线。默认 UBSan 构建的五轮 A/B 见 `docs/logs/cache-pool-ab-sanitized.log`，对应统计见 `cache-pool-ab-sanitized-summary.log`；统一 `-O2 -g` 构建的九轮 A/B 见 `cache-pool-ab.log`，中位数与设备次数见 `cache-pool-ab-summary.log`。单块和热查找基本持平，十块事务降低 2.28%；确定可证的收益是预热后稳态堆分配为 0。20 次严格 UBSan 重复见 `cache-pool-repeat.log`，独立测试、掉电注入、inode 官方测试和基准汇总见 `cache-pool-ubsan.log`，官方缓存 23 项见 `cache-pool-official-cache-test.log`，完整门禁见 `cache-pool-full-gate.log`。

目录间接块映射保留以 `cb68e07` 为基线，交替九轮原始结果见 `docs/logs/inode-directory-ab.log`，中位数、所有权和设备次数见 `inode-directory-ab-summary.log`。20 次严格 UBSan 重复见 `inode-directory-repeat.log`，独立测试、官方 inode/cache、掉电注入和基准汇总见 `inode-directory-ubsan.log`，三轮门禁基准见 `inode-directory-results.log`，完整门禁见 `inode-directory-full-gate.log`。32/140 块目录末项与未命中分别降低 12.93%–13.71%/20.16%–21.33%；完整扫描间接块获取降为 1 次，但每操作增加一次模拟设备读，取舍与噪声限制见优化记录 15。

文件表有界空闲栈以 `c97d1f1` 为基线，九轮原始结果见 `docs/logs/file-table-ab.log`，统计见 `file-table-ab-summary.log`。20 次严格 UBSan 重复见 `file-table-repeat.log`，独立测试、官方 inode/cache、普通文件 I/O、掉电注入、缓存交接和基准汇总见 `file-table-ubsan.log`，三轮门禁基准见 `file-table-results.log`。前部保留 32,768/65,535 槽时尾部回收分配分别降低 99.74%/99.87%，单槽稳态基本持平；基线正确性测试仅移除基线不存在的 `next_free` 字段检查后，仍在 LIFO 复用断言失败，见 `file-table-baseline-test.log`。

目录名称固定槽内联比较复用 `inode_directory_ab.sh` 与 `inode_directory_analyze.py`，以 `a02f78b` 导出的基线交替九轮，原始结果见 `docs/logs/inode-directory-name-ab.log`，统计见 `inode-directory-name-ab-summary.log`。20 次严格 UBSan 重复见 `inode-directory-name-repeat.log`，扩展 UBSan 汇总见 `inode-directory-name-ubsan.log`，完整门禁见 `inode-directory-name-full-gate.log`。12/32/140 块目录末项与未命中均获得 7.02%–33.83% 的中位收益，首项处于噪声范围；缓存所有权和模拟设备读写次数不变。
