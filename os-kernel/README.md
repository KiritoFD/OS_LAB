# AArch64 教学内核：从裸机到可靠文件系统

复旦大学《操作系统（H）》课程实验与操作系统设计赛内核工程。作者：肖阳（24300240055）。

本项目在 QEMU `virt` 上从零实现四核 AArch64 操作系统，覆盖引导、物理内存、进程与调度、异常与系统调用、用户虚拟内存、中断、VirtIO 块设备、日志文件系统、管道、Shell 和 `mmap`。在完成课程功能后，进一步优化块缓存索引、日志提交、并发块分配、目录查找、inode 分配、缓存所有权交接、内存 inode 查找、inode 写入元数据同步、目录间接块映射保留、文件表有界空闲栈、目录名称固定槽内联比较，并提供性能基准、逐写入点崩溃注入、Final 竞态修复和完整串行回归。

![真实启动日志](docs/assets/lab0-boot.png)

## 已实现功能

| 模块 | 能力 |
|---|---|
| 启动与架构 | AArch64 四级启动、异常向量、四核启动、BSS 初始化、GICv3 与 ARM 通用定时器 |
| 内存管理 | O(1) 物理页分配、小块分配器、四级页表、用户/内核隔离、按需缺页、COW、共享零页、懒堆 |
| 进程管理 | 进程树、PID 位图、fork/exec/exit/wait、10 ms 抢占式轮转、僵尸回收、kill |
| 系统调用 | `x8` 调用号与 `x0–x5` 参数约定，文件、进程、内存、管道等系统调用 |
| 并发与同步 | 自旋锁、睡眠锁、等待队列、条件变量、可打断/不可打断等待、DMA 提交保护 |
| 设备与 I/O | UART 控制台、VirtIO-blk 请求与完成中断、MBR 分区解析 |
| 文件系统 | inode 生命周期、直接/间接块、目录、LRU 块缓存、WAL、checkpoint/recovery |
| 用户接口 | 文件描述符、Exec、多级管道、重定向、Shell 行编辑、持久 EOF、mmap/munmap、用户页 NX |
| 验证体系 | 官方课程测试、独立性能基准、掉电注入、Final QEMU 集成回归 |

## 快速开始

推荐使用 Ubuntu 24.04 或 WSL2 Ubuntu 24.04。不要把工程放在 `/mnt/*` 下构建或运行 QEMU；Windows 用户先复制到 WSL 原生目录。

```bash
cd ~
git clone https://github.com/KiritoFD/OS_LAB.git OS_LAB
cd OS_LAB/os-kernel
./scripts/setup-wsl.sh --install   # 仅首次；普通用户需要 sudo
./scripts/build.sh                 # 构建 musl、内核、用户程序和 sd.img
./scripts/run.sh                   # 串行启动 QEMU，按 Ctrl+C 退出
```

`setup-wsl.sh` 不带参数时只检查环境；`build.sh` 可从任意工作目录调用，默认输出到 `build/`，可用 `BUILD_DIR` 和 `JOBS` 覆盖。`run.sh` 使用文件锁避免两个进程同时写 raw 镜像。若需 GDB，在另一个终端运行 `gdb-multiarch build/src/kernel8.elf`，连接 `localhost:1234`。

Docker 环境也可用：

```bash
docker build -t aarch64-os-lab .
docker run --rm -it -v "$PWD:/os" aarch64-os-lab
# 容器内执行 ./scripts/build.sh
```

容器仅提供构建工具，QEMU 串口与回归仍在 Linux/WSL 主机运行。

## 测试

```bash
./scripts/verify.sh
```

该入口串行执行 Lab1（三次）、Lab2、Lab3、干净 Mock 构建下的 Lab5/Lab6、目录块边界与空洞测试、目录间接块映射保留测试、块分配正确性测试、inode 分配正确性测试、内存 inode 索引并发测试、缓存崩溃注入、缓存所有权交接压力测试、事务对象池正确性测试、三轮缓存/分配/目录/inode 分配/内存 inode 查找基准和 Final QEMU 回归。Final 回归会验证 `usertests`、`mmaptest`、课程要求的 `mkdir/echo重定向/cat/ls` 文件系统命令、多级管道与 Console 编辑。结果保存于 `docs/logs/`，不能只凭脚本退出码代替功能断言。

需要重复验证间歇性竞态时，可从分层入口运行 `./scripts/verify-final.sh --profile release`。独立使用 repeat driver 时先构建 `OS_LAB_EXTENDED_IMAGE=ON` 的 `build/final-extended/`，再执行 `OS_BUILD=build/final-extended QTEST_BASE_IMAGE=build/final-extended/boot/sd.img QTEST_EXTENSIONS=1 python3 docs/tools/repeat_final.py --runs 30 --cpus 4`。脚本保存每轮 host/guest 日志和 image hashes，并要求官方 Final、`vm_bonus_test` 及所有注册扩展 family marker，同时核对 guest wait status。

G00–G11 分层入口为 `./scripts/verify-final.sh --profile quick|full|release`；Windows 用户使用外层 `scripts/verify-final-wsl.ps1`。源码/build/raw image 均在 WSL 原生 `/tmp` 的唯一 run 目录中处理，只有证据日志复制回工作区。`quick` 会明确停止在 build failure 并标记 QEMU 为 BLOCKED；不能把未生成镜像当作测试通过。

官方磁盘镜像保持 1000 个文件系统块且不安装验证专用 runner。`OS_LAB_EXTENDED_IMAGE=ON` 仅供独立验证构建使用：安装 `finaltests` 并生成 4096-block 文件系统镜像；mkfs 预检列出所有二进制数据/间接块占用，并在超过可用空间或单文件上限时失败。

本轮交付以 [Final 验证记录](docs/FINAL-VALIDATION.md)为准。下列串行结果属于历史版本。当前 Final 入口拒绝 stress，默认跳过短压力和 PID 压力循环。

```text
Lab1: kalloc_test PASS × 3（Usage 1187 / 1185 / 1188）
Lab2: proc_test PASS
Lab3: vm_test PASS，user_proc_test PASS
Lab5: cache_test 23/23
Lab6: inode_test 八项通过
Block allocation: cache_alloc_test OK
Directory scan: inode_lookup_test OK
Directory name comparison: full14 empty NUL-tail common-prefix OK
Directory indirect mapping: inode_directory_test OK
File table freelist: file_table_test OK
Inode allocation: inode_alloc_test OK
In-memory inode index: inode_index_test OK
Cache crash injection: 22/22
Cache ownership handoff: cache_handoff_test OK
Cache transaction pool: cache_pool_test OK
Final: USERTESTS / MMAPTEST / SHELL_IO / CONSOLE_EOF / FILESYSTEM_SMOKE / DEVICE_FILE 全部 OK
```

2026-12-11 又在 GitHub 发布快照的干净导出 `/root/OS_LAB-github` 中，从头构建 musl、内核、用户程序和磁盘镜像，并重新通过 `./scripts/verify.sh`。本轮 Lab1 三次 `Usage` 为 1186、1185、1184；Lab2 `proc_test PASS`；Lab3 `vm_test PASS`、`user_proc_test PASS`；Lab5 缓存 23/23；Lab6 inode 八项通过；Final 六项全部 OK。Final 的 `FILESYSTEM_SMOKE` 覆盖普通文件和目录操作，`DEVICE_FILE` 覆盖 Console inode 的设备读写。详细日志见 `docs/logs/lab1-gate-run*.log`、`lab2-gate-run1.log`、`lab3-gate-run1.log`、`lab5-cache-test.log`、`lab6-inode-test.log`、`final-build.log` 和 `final-regression-native.log`。

## 优化成果

块缓存新增 32 个哈希桶，将命中查找从全表遍历改为桶内查找，缓存计数改为 O(1)，淘汰从 LRU 尾部选择候选。日志 checkpoint 删除每块冗余日志读，直接提交事务私有快照，并修复 `CacheOp` 对象泄漏。

五轮交替 A/B 中位结果（同一 WSL 主机、同一编译选项）：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 单块事务 | 2.062 μs/op | 1.924 μs/op | 降低 6.69% |
| 十块事务 | 13.275 μs/op | 10.655 μs/op | 降低 19.74% |
| 热缓存查找 | 0.321 μs/op | 0.304 μs/op | 噪声范围，不单独宣称提速 |

确定性改进是两类事务的 checkpoint 设备读分别从 20,000/50,000 降为 0，写次数不变。新增测试在十块事务的 22 个设备写入点逐一模拟掉电，验证恢复结果为完整旧值或完整新值。原始数据见 [A/B 日志](docs/logs/optimization-ab.log) 与 [崩溃注入日志](docs/logs/cache-crash-injection.log)，详细设计见 [优化记录](docs/optimization-02-cache-index.md)。

块分配路径新增并发扫描提示，从上次分配位置或最近释放位置开始查找空闲位，并保留完整回绕扫描作为正确性兜底。五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 顺序分配 1024 块 | 127.982 μs/op | 1.586 μs/op | 降低 98.76% |
| 尾部释放复用 | 252.083 μs/op | 3.890 μs/op | 降低 98.46% |
| 近满位图扫描 | 942.058 μs/op | 1.477 μs/op | 降低 99.84% |

三类工作负载的设备读写次数均不变。新增测试覆盖回绕后的精确复用和四线程并发释放/重分配，原始数据见 [分配 A/B 日志](docs/logs/optimization-alloc-ab.log)，设计见 [分配优化记录](docs/optimization-03-allocation-hint.md)。

目录查找改为按 512 字节块扫描：每个目录块只映射并获取一次缓存，直接比较块内 32 个 `DirEntry`，不再为每个目录项重复调用 `inode_read()`。插入仍扫描完整目录以拒绝空洞后的重复名，同时记录首个空洞。五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 1024 项目录首项查找 | 0.259 μs/op | 0.257 μs/op | 降低 0.77%，基本不变 |
| 末项查找 | 436.634 μs/op | 23.584 μs/op | 降低 94.60%，约 18.5 倍 |
| 未命中查找 | 438.509 μs/op | 23.645 μs/op | 降低 94.61%，约 18.5 倍 |

末项和未命中查找的缓存获取/释放次数从每次 1,664 次降至 52 次，模拟设备读写次数不变。新增测试覆盖 300 项目录、直接块到间接块边界、删除空洞、空洞后的重复名和最早空洞复用，原始数据见 [目录 A/B 日志](docs/logs/optimization-inode-ab.log)，设计见 [目录优化记录](docs/optimization-04-directory-scan.md)。

inode 分配新增原子滚动提示，从上次分配位置继续扫描，释放最后一个链接时只降不升地发布该 inode 号，并保留完整回绕扫描。inode 表块原有的睡眠锁继续保证检查与占用互斥，没有增加全局分配锁。五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 顺序分配 1022 个 inode | 136.082 μs/op | 1.539 μs/op | 降低 98.87%，约 88.42 倍 |
| 尾部释放复用 | 281.714 μs/op | 6.128 μs/op | 降低 97.82%，约 45.97 倍 |
| 高占用表精确复用 | 139.176 μs/op | 93.961 μs/op | 降低 32.49%，约 1.48 倍 |

三类工作负载的设备读分别从 64,367/65,536/192 降为 127/0/127，写次数均不变。新增测试覆盖回绕、非连续集合精确复用和四线程连续 8 轮并发分配/释放/重分配，最终实现重复 20 次全部通过。原始数据见 [inode 分配 A/B 日志](docs/logs/inode-alloc-ab.log)，设计见 [inode 分配优化记录](docs/optimization-05-inode-allocation.md)。

inode 分配扫描进一步按表块分组，同一块内的连续候选只获取一次缓存，跨块时先释放旧块，保持单表块锁和原有回绕顺序。以 `35e996d` 为基线交替运行五轮，高占用表精确复用从 56.436 降至 17.462 μs/op（降低 69.06%）；顺序分配 1.493 → 1.543 μs/op（增加 3.35%），尾部复用 5.702 → 5.647 μs/op，设备读写次数均不变。优化版有一轮高占用扫描慢于当轮基线，不宣称逐轮稳定提速。边界测试、20 次并发重复和严格 UBSan 均通过，详见 [分组扫描记录](docs/optimization-08-inode-alloc-scan.md) 与 [A/B 日志](docs/logs/inode-alloc-scan-ab.log)。

块分配扫描进一步按 bitmap 块分组，同一块只获取一次缓存，块内按 64-bit cell 检查空闲位并用 `ctz` 选择首个空闲 bit；提示指向的首个候选仍走原位图快速路径，避免给顺序分配和立即复用增加固定字扫描开销。以 `c165194` 为基线五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 顺序分配 1024 块 | 1.495 μs/op | 1.416 μs/op | 降低 5.28% |
| 尾部释放复用 | 3.783 μs/op | 3.796 μs/op | 增加 0.34%，基本不变 |
| 近满位图全表扫描 | 2230.455 μs/op | 12.870 μs/op | 降低 99.42%，约 173.3 倍 |

三类工作负载的设备读写次数均不变。新增测试覆盖 64-bit 字边界、bitmap 块边界和最后部分块；最终实现重复 20 次全部通过，严格 UBSan 下独立测试、官方 23 项缓存测试、八项 inode 测试、22 点掉电注入和基准均通过。初始字扫描曾使常见路径回退 3–4%，加入首 bit 快速路径后顺序分配不再回退，尾部复用处于噪声范围。原始数据见 [位图扫描 A/B 日志](docs/logs/cache-alloc-scan-ab.log)，设计见 [位图分组字扫描记录](docs/optimization-09-bitmap-word-scan.md)。

inode 写入将直接块、间接指针和文件大小的元数据同步合并到 `inode_write()` 返回前一次完成，相同大小覆盖则完全跳过 inode 元数据同步。以 `41742e9` 为基线五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 新建 4 KiB | 11.039 μs/op | 8.963 μs/op | 降低 18.81% |
| 间接块边界追加 3.5 KiB | 13.139 μs/op | 10.934 μs/op | 降低 16.78% |
| 相同大小覆盖 4 KiB | 5.839 μs/op | 5.340 μs/op | 操作次数不变，不单独宣称收益 |

新建和追加路径的 inode 元数据同步分别从 17 次/操作和 9 次/操作降为 1 次/操作，三类设备读写次数均不变。新增测试覆盖提交前可见性、8 块写入、首次间接块分配和相同大小覆盖；20 次重复、严格 UBSan 与完整串行门禁均通过。原始数据见 [写入 A/B 日志](docs/logs/inode-write-ab.log)，设计见 [inode 写入同步合并记录](docs/optimization-10-inode-write-sync.md)。

可靠性修复同时消除文件描述符层与 `kalloc()` 的容量冲突：普通文件读写不再申请超过 2 KiB 的缓冲，而是在一次调用内复用受限缓冲分块处理，每个写块仍独立提交事务。新增测试覆盖 2 KiB 边界、跨块、短读、`O_APPEND`、复制与分配失败；旧实现由同一严格分配器测试复现失败，修复后 20 次重复和严格 UBSan 均通过。本轮不宣称性能收益，详见 [普通文件 I/O 修复记录](docs/optimization-11-file-io-chunking.md)。

inode 清理改为按 bitmap 块批量释放：最大文件的 141 个块号一次提交，每个 bitmap 块只获取、同步和释放一次。以 `d0e2bfd` 为基线五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 单块文件 | 2.148 μs/op | 2.130 μs/op | 降低 0.84%，基本持平 |
| 12 个直接块 | 4.099 μs/op | 2.174 μs/op | 降低 46.96%，约 1.89 倍 |
| 最大 140 数据块 + 间接块 | 26.068 μs/op | 3.198 μs/op | 降低 87.73%，约 8.15 倍 |

后两类负载的 `free()` 调用分别从 12/141 次降为一次 `free_many()`；事务设备读写次数不变，立即写测试中最大文件的 bitmap 写从 141 次降为 1 次。新增测试覆盖重复/无效块、幂等、跨 bitmap 块和分配提示；20 次重复、严格 UBSan 与完整串行门禁均通过。原始数据见 [清理 A/B 日志](docs/logs/inode-clear-ab.log)，设计见 [inode 批量清理记录](docs/optimization-12-inode-clear-batch.md)。

单次 inode 读写现在保留一个间接块映射，跨 128 个间接数据块时不再逐块获取/释放同一间接块；目录扫描继续保持一次性映射。以 `2c41838` 为基线五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 12 个直接块读取 | 1.708 μs/op | 1.700 μs/op | 降低 0.47%，基本持平 |
| 单间接块读取 | 0.284 μs/op | 0.294 μs/op | 增加 3.52%，绝对差 0.010 μs/op |
| 128 个间接块读取 | 71.660 μs/op | 53.291 μs/op | 降低 25.63% |
| 完整 140 块读取 | 76.096 μs/op | 59.200 μs/op | 降低 22.20% |
| 8 块间接覆盖写 | 7.912 μs/op | 7.171 μs/op | 降低 9.37% |

128 间接块读取的间接块 acquire 从每操作 128 次降为 1 次，8 块覆盖写从 8 次降为 1 次，数据块同步次数不变。完整文件读取的设备读从 70,000 增至 70,500 次，即每操作多 1 次，原因是长期保留间接块占用一个缓存槽；其余负载设备读写次数不变。新增测试覆盖完整 140 块内容、非对齐跨边界、稀疏洞、EOF、零长度和两个 inode 并发读写，20 次严格 UBSan 重复通过。原始数据见 [映射 A/B 日志](docs/logs/inode-map-ab.log)，设计见 [间接块映射保留记录](docs/optimization-13-inode-map-retention.md)。

缓存事务对象改为有界复用：已完全退休的 `CacheOp` 和 `LogRecord` 分别进入最多 32 个和 128 个的空闲链表，仍由原缓存全局锁保护，池满时正常释放。官方测试与 WAL/checkpoint/恢复语义不变。相同 `-O2` 构建的九轮交替 A/B 中，单块事务 1.589 → 1.593 μs/op（基本持平），十块事务 8.520 → 8.326 μs/op（降低 2.28%），热查找 0.141 → 0.140 μs/op（基本持平）；设备读写次数不变。独立测试直接证明预热后顺序与并发事务的堆分配均为 0，并覆盖池上限、溢出和分配失败；20 次重复与严格 UBSan 通过。时间收益仅适用于 Mock `malloc/free` 环境，不宣称单块路径提速。原始数据见 [对象池 A/B 日志](docs/logs/cache-pool-ab.log)，设计见 [事务对象池记录](docs/optimization-14-cache-object-pool.md)。

目录查找在一次调用期间保留共享间接块映射：12 个直接块仍只做 12 次数据块获取；140 块目录完整扫描的总获取次数从 268 降为 141，间接块获取从 128 次降为 1 次。九轮交替 A/B 中，32 块目录末项/未命中分别降低 13.71%/12.93%，140 块目录分别降低 21.33%/20.16%，直接目录和首项基本持平。保留间接块会多占一个缓存槽，间接目录完整扫描每操作增加一次模拟设备读，写次数不变；不宣称设备 I/O 改善或逐轮稳定提速。独立测试覆盖直接/间接边界、最大目录、稀疏洞、洞后重复名拒绝、最早空洞复用和所有权平衡，20 次严格 UBSan 重复及完整门禁通过。原始数据见 [目录映射 A/B 日志](docs/logs/inode-directory-ab.log)，设计见 [目录映射保留记录](docs/optimization-15-directory-map-retention.md)。

全局文件表分配改为有界 LIFO 空闲栈：65,536 个槽在初始化时一次链接，分配摘链、最终关闭入链，均为 O(1)；空闲链接复用 `FD_NONE` 状态下无语义的联合槽，不增加对象体积。九轮交替 A/B 中，前部保留 32,768/65,535 槽时尾部回收分配从 32.270/64.639 μs/op 降至 0.085/0.084 μs/op，单槽稳态基本持平。独立测试覆盖耗尽、完整回收、LIFO 复用、`dup` 延迟回收和八线程 40,000 次并发分配，20 次严格 UBSan 重复通过。原始数据见 [文件表 A/B 日志](docs/logs/file-table-ab.log)，设计见 [文件表空闲栈记录](docs/optimization-16-file-table-freelist.md)。

目录名称比较改为固定 14 字节槽内联比较，保持 `strncmp` 的 early-NUL 与无终止符完整长度语义，目标文件不再引用外部 `strncmp`。九轮交替 A/B 中，12 块目录末项/未命中分别降低 19.94%/33.83%，32 块目录降低 7.02%/11.05%，140 块目录降低 9.67%/11.23%；首项差异处于噪声范围。缓存所有权和模拟设备读写次数均不变。新增原始槽测试覆盖完整 14 字节、空名称、NUL 后残片、公共前缀和早期不匹配，20 次严格 UBSan 重复通过。原始数据见 [名称比较 A/B 日志](docs/logs/inode-directory-name-ab.log)，设计见 [目录名称比较记录](docs/optimization-17-directory-name-compare.md)。

自旋锁优化实验测试了删除普通预读、只执行一次 acquire test-and-set 的候选实现。原生基准直接编译真实 `spinlock.c`，避免文件系统 Mock 锁掩盖该路径；基线和候选各通过 20 次严格 UBSan 正确性重复。九轮交替 A/B 中，无竞争获取/释放中位仅降低 0.04%（噪声范围），已持锁时尝试失败增加 54.82%，8 线程竞争降低 22.62% 但波动明显。因稳态无收益且失败路径明显回退，候选已撤回，最终保留基线实现。这是 WSL x86-64 微基准，不代表 QEMU 端到端性能。原始数据见 [自旋锁 A/B 日志](docs/logs/spinlock-ab.log)，取舍见 [自旋锁实验记录](docs/optimization-18-spinlock-atomic-acquire.md)。

目录名称长度候选在 `directory_lookup()` 中预计算查询名长度，并逐项比较到该长度。它与固定 14 字节槽比较语义等价，基线与候选各通过 20 次严格 UBSan，另补测目录项提前 NUL 的不匹配边界。九轮 A/B 的首项和末项只有 0.5–4% 混合变化，未命中约有 0.4–2.8% 回退，设备 I/O 和缓存所有权计数不变；变化落在噪声范围且无一致收益，候选已撤回。测试扩展保留在最终源码中。原始数据见 [名称长度候选 A/B 日志](docs/logs/inode-directory-name-length-ab.log)，取舍见 [名称长度实验记录](docs/optimization-19-directory-name-length.md)。新增目录项提前 NUL 的正确性边界测试已保留。

slab 档位选择也测过 CLZ 候选：CLZ 微基准明显快于循环，但按官方分布的 alloc/free 五轮 3 胜 2 负，配对变化约 -0.7% 到 +1.8%，因此生产 allocator 维持循环选择器。测试门禁和 A/B 复现脚本保留，方便复查，不宣称系统性能提升。见 [CLZ slab 选择实验记录](docs/optimization-20-slab-selector-clz.md)。

缓存获取/释放路径把所有者与等待者计数改为 relaxed 原子操作，在保留每块睡眠锁和淘汰安全的前提下，将每轮四次全局锁往返降为一次。五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 单块事务 | 1.572 μs/op | 1.423 μs/op | 降低 9.48% |
| 十块事务 | 8.646 μs/op | 7.783 μs/op | 降低 9.98% |
| 热缓存查找 | 0.262 μs/op | 0.132 μs/op | 降低 49.62% |

三类设备读写次数均不变。新增八线程、五倍缓存阈值的并发淘汰测试，最终实现重复 20 次全部通过，严格 UBSan 下官方测试、掉电注入和 handoff 测试通过。后两轮 A/B 主机噪声明显且各有一项单轮回归，因此不宣称逐轮稳定提速。原始数据见 [缓存交接 A/B 日志](docs/logs/cache-lock-ab.log)，设计见 [缓存交接优化记录](docs/optimization-06-cache-handoff.md)。

内存 inode 查找新增 64 个固定哈希桶，保留原全局链表和 `deleting` 生命周期规则，只把 get 的全表线性扫描改为桶内扫描。五轮交替 A/B 中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 最新 inode（MRU） | 0.048 μs/op | 0.050 μs/op | 增加 4.17% |
| 最老 inode（尾部） | 1.903 μs/op | 0.063 μs/op | 降低 96.69% |
| 混合访问 | 0.884 μs/op | 0.070 μs/op | 降低 92.08% |

测量阶段设备读写均为 0。MRU 回退来自额外哈希计算与桶链遍历，绝对差约 0.002 μs/op；本轮保留该取舍，不宣称所有模式提速。新增八线程同键获取与 511 个常驻 inode 交错访问测试，重复 20 次全部通过，严格 UBSan 下索引、inode 与缓存测试通过。原始数据见 [inode 索引 A/B 日志](docs/logs/inode-index-ab.log)，设计见 [inode 索引优化记录](docs/optimization-07-inode-index.md)。

## 文档与过程资料

- [总体设计文档](docs/DESIGN.md)：搭建思路、模块设计、实现重点、优化与限制。
- [交接与审计记录](docs/HANDOVER.md)：阶段状态、官方任务对应关系和验证证据。
- [验证工具说明](docs/tools/README.md)：门禁、日志解析、截图与 PDF 工具。
- [竞赛交付审计](docs/COMPETITION-AUDIT.md)：赛题逐项对应、凭证扫描与发布状态。
- [Final 可靠性修复](docs/reliability-final-races.md)：VirtIO 完成中断与 UART 多核读取竞态的根因、证据和重复回归。
- [优化基线](docs/optimization-01-baseline.md)、[块缓存优化](docs/optimization-02-cache-index.md)、[块分配优化](docs/optimization-03-allocation-hint.md)、[目录按块扫描](docs/optimization-04-directory-scan.md)、[inode 分配优化](docs/optimization-05-inode-allocation.md)、[缓存交接优化](docs/optimization-06-cache-handoff.md)、[内存 inode 索引优化](docs/optimization-07-inode-index.md)、[inode 表块分组扫描](docs/optimization-08-inode-alloc-scan.md)、[位图分组字扫描](docs/optimization-09-bitmap-word-scan.md)、[inode 写入同步合并](docs/optimization-10-inode-write-sync.md)、[普通文件 I/O 修复](docs/optimization-11-file-io-chunking.md)、[inode 批量清理](docs/optimization-12-inode-clear-batch.md)、[间接块映射保留](docs/optimization-13-inode-map-retention.md)、[事务对象池](docs/optimization-14-cache-object-pool.md)、[目录间接块映射保留](docs/optimization-15-directory-map-retention.md)、[文件表有界空闲栈](docs/optimization-16-file-table-freelist.md)、[目录名称固定槽内联比较](docs/optimization-17-directory-name-compare.md)、[单次原子自旋锁获取](docs/optimization-18-spinlock-atomic-acquire.md)。
- 实验报告：[Lab0](docs/24300240055-lab0.pdf)、[Lab1](docs/24300240055-lab1.pdf)、[Lab2](docs/24300240055-lab2.pdf)、[Lab3](docs/24300240055-lab3.pdf)、[Lab4](docs/24300240055-lab4.pdf)、[Lab5](docs/24300240055-lab5.pdf)、[Lab6](docs/24300240055-lab6.pdf)、[Final](docs/24300240055-final.pdf)。
- 报告 Markdown 源文件与 `docs/assets/` 中由真实日志渲染的截图一并保留；Git 历史记录各阶段开发过程。

## 目录导航

```text
src/start.S, src/main.c     启动入口与内核初始化
src/aarch64/                异常向量、上下文、页表与汇编入口
src/kernel/                进程、调度、同步、系统调用与内存管理
src/driver/                UART、定时器、GIC、VirtIO
src/fs/                    块缓存、日志文件系统与 inode
src/user/                  静态用户程序与 Shell
src/test/                  QEMU 内核集成测试
src/fs/test/               官方 Mock 测试
src/fs/bench/              独立性能、正确性与崩溃注入测试
boot/                      镜像布局与生成脚本
musl/                      随仓库提供的 C 运行库源码
scripts/                   环境检查、构建、运行与验证入口
docs/                      设计、报告、过程资料、日志与截图
```

## 已知限制

当前采用单块原子写文件系统模型，没有真实硬件掉电级 flush；共享文件页注册表容量固定；Exec 为 eager ELF 装载；没有交换空间或优先级调度。日志缓存保证模拟掉电下的原子恢复，不等同于商用存储设备的事务保证。详细边界见 [设计文档](docs/DESIGN.md#已知限制与后续工作)。

## 许可与第三方材料

项目原创代码遵循 [LICENSE](LICENSE)。`musl/` 遵循其随附的 MIT 许可；`boot/` 中 Broadcom/Raspberry Pi 引导固件遵循各自随附许可，分发时应保留 `COPYING.linux`、`LICENCE.broadcom` 等文件。课程实验指导书和报告引用的官方页面权利归原作者所有。
