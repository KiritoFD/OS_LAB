# LabFinal Bonus A/B/C Plan and Evidence

No Bonus item is marked complete until it has real guest behavior, boundary/error tests, resource/lifecycle tests, and a current log on the release commit.

## Bonus A — Unix filesystem

BA1 `pread64/pwrite64`; BA2 `ftruncate/truncate`; BA3 `fsync/fdatasync`; BA4 `getcwd`; BA5 `linkat`; BA6 atomic `renameat`; BA7 `statfs/fstatfs`; BA8 `O_SYNC/O_DSYNC`; BA9 `getdents64`; BA10 strengthened `*at`/FD extension; BA11 bounded resource recovery.

### BA1：共享文件描述符上的定位读写（2026-12-25，main 工作区）

**用途**：一个进程顺序读取文件时，另一个进程可以通过继承的 fd 更新文件头。若使用 `lseek → write → lseek`，中间的游标对另一进程可见，最后一次 `lseek` 还可能覆盖它已经读出的进度。BA1 让 musl 的 `pread` 和 `pwrite` 直接指定位置，全程不写共享的 `File.off`。

```c
// fd 内容起初为 "hello\n"，即使 fd 带 O_APPEND 也遵循下面的行为。
lseek(fd, 2, SEEK_SET);
pwrite(fd, "XY", 2, 1);    // 文件变为 "hXYlo\n"，游标仍为 2
pread(fd, buf, 6, 0);      // 读出文件头，游标仍为 2
read(fd, buf, 1);          // 读出 'Y'，游标变为 3
```

**接口与实现**（课程 Final §8、`spec.md` §6 BA1）：

- `src/kernel/sysfile.c` 通过 musl 的 AArch64 系统调用号 67/68 接收有符号 64 位偏移。负偏移或超出 `LONG_MAX` 的长度返回 `EINVAL`；无效 fd 或错误读写模式返回 `EBADF`，非零长度的无效用户缓冲区返回 `EFAULT`。在文件加锁前检查完整区间，读入用户页时处理 COW。管道、控制台返回 `ESPIPE`，定位读目录返回 `EISDIR`。
- `src/fs/file.c` 让普通和定位 I/O 共用 2 KiB 分块传输，只有普通 I/O 成功后才更新共享游标。`pwrite` 选择 POSIX 语义：即使设置 `O_APPEND`，仍使用显式偏移；Linux 的 `pwrite` 在该标志下实际追加。普通 `write` 仍按 `O_APPEND` 追加。内存 inode 的 `io_lock` 串行化一次传输与 `lseek`，每个写分块先开始事务再取 inode 数据锁，释放数据锁后提交。锁序见 [接口说明](FINAL-INTERFACES.md)。
- `src/fs/inode.c` 允许普通文件越过 EOF 写入，未分配的整块按零读取；新块由缓存清零。磁盘格式仍为 12 个直接块和 128 个间接数据块，最大 71,680 字节。从上限前 3 字节开始写 4 字节返回 3，从上限起非空写返回 `EFBIG`。`src/fs/cache.c` 提供可失败的块分配，保留课程 `alloc` 的耗尽契约。磁盘满时返回已写入的前缀长度，未写入时返回 `ENOSPC`；若刚分配间接索引就没有数据块，在本事务内归还索引。
- `src/kernel/paging.c` 在 inode 锁内发布新共享页，避免刚读完文件但尚未发布时漏掉并发 `pwrite`。读路径叠加共享页内容，写路径同步更新驻留共享页。调试时，8,175 字节的文件映射两页后 `munmap` 使其变为 8,192 字节（[复现日志](logs/ba1-eof-before.log)）；现在每段写回都在锁内按当前 EOF 裁剪，`pread` 从偏移 1 只能读到 8,174 字节。

#### BA1 复现

从 WSL2 原生目录的 `os-kernel/` 执行：

```sh
cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0
cmake --build build --target libc -j8
cmake --build build --target image -j8
QTEST_GUEST_LOG=docs/logs/ba1-guest.log python3 docs/tools/qtests.py
python3 docs/tools/repeat_final.py --runs 2 --output-dir build/ba1-reuse
cmake -S src/fs/test -B src/fs/test/build
cmake --build src/fs/test/build --target file_io_test -j4
./src/fs/test/build/file_io_test
```

交互式 shell 可单独运行 `piotest`，默认以 `O_EXCL` 创建 `ba1-data`，成功后删除。自动回归的 `piotest --fixture qt-<本轮标识>.txt` 复用并检查 shell 重定向生成的 `hello\n`，完成测试后 `ls` 核对文件名消失。这样复用 1,000 块镜像时不会每轮遗留一个文件。

#### BA1 实测结果

`main` 基线 `d300e0d` 加工作区修改，WSL2 原生目录干净构建，AArch64 GCC 13.3.0、CMake 3.28.3、Ninja 1.11.1、QEMU 8.2.2，`virt` / Cortex-A72 × 4 / 4 GiB。`src/user/CMakeLists.txt` 对四个 guest 测试程序使用 `-Os`，包含 `piotest`（17,536 字节）的新镜像占 842/1,000 块，仍可容纳 `usertests` 的 140 块文件及其索引。

| 验证 | 结果 | 证据 |
|---|---|---|
| musl `pread/pwrite` | 追加模式、dup/fork 游标、跨页 COW、4 GiB 偏移、坏指针和权限、稀疏空洞、短写、删除后读写均通过 | [串口](logs/ba1-guest.log) · [片段](assets/ba1-piotest.png) |
| 并发与映射 | 父进程顺序写 16 次，子进程在偏移 4096 起定位写 16 次，区域内容正确且共享游标为 16；跨页 `MAP_SHARED` 双向修改可见，解除映射后 EOF 正确 | [用例](../src/user/piotest/main.c) |
| Final | 8/8 标记通过，含 `POSITIONED_IO: OK`；同一镜像再运行 2/2 通过 | [首次](logs/ba1-output.log) · [复用](logs/ba1-reuse.log) |
| 资源回收 | 同一镜像再次启动，连续执行无参数 `piotest` 10/10 通过。对比启动前、停止后 MBR 第二分区的块位图和有效 inode 号集合，逐项相同：845 块、15 个 inode | [生命周期](logs/ba1-lifecycle.log) |
| 宿主机 UBSan Mock | 仅余一块时首次间接写返回 `ENOSPC`，归还索引后从偏移 1 写 513 字节实际写入 511 字节；最后引用释放后可重新分配。Lab5 缓存 23 项、Lab6 inode 8 项及 22 个缓存掉电注入点通过 | [测试输出摘要](logs/ba1-mock.log) |

首次启动前 SHA-256：`kernel8.elf` 为 `1c581a8163d900e3e62b68c458dc0e07296faba190fc09cd12a31e153706bb06`，`sd.img` 为 `f216e39479d4e7d00d0700fa6b01d129ca728b00b9337c3f381c19f1d119f72a`。以上是 BA1 工作区验证；跨多个事务的大写入不保证整次掉电原子性。

### BA2：`ftruncate` / `truncate`

BA2 让普通文件可以在不改变打开文件游标的情况下改变 EOF，并把缩小后的空间交还给位图。AArch64 的 `ftruncate`（46）检查 fd 类型、写权限、负长度和课程文件上限；`truncate`（45）先复制并解析路径，再在 inode 操作锁内执行相同的 resize 逻辑。目录、管道、只读 fd、负长度、超过 `INODE_MAX_BYTES` 和坏用户路径都返回明确错误。

实现位于 `src/kernel/sysfile.c` 的 `resize_inode`、`sys_ftruncate`、`sys_truncate`，以及 `src/fs/inode.c` 的 `inode_resize`：

- 缩小到非块边界时清零保留块的 EOF 尾部；所有后续直接块、间接数据块和空的间接索引块在同一事务中从 inode 与 bitmap 回收。
- 增长采用稀疏零区语义，不为未写入的空洞强制消耗数据块；如果旧 EOF 所在块已经存在，增长前会清掉其尾部残留字节。
- `io_lock → begin_op → inode lock` 串行化 resize 与普通 I/O。resize 成功后调用 `shared_page_write` 清零所有仍存活的 `MAP_SHARED` alias，避免缩小后的旧数据在后续增长时重新出现；路径版 `truncate` 也覆盖该一致性路径。
- 目录删除只回收完整的空尾块，保留课程 16 字节目录槽和旧目录 `read/getdents64` 的游标语义；这使重复 create/unlink 不会永久消耗根目录块。

#### BA2 实测

在 WSL2 原生目录用 `cmake --build build --target image -j4` 生成镜像，随后执行：

```sh
QTEST_GUEST_LOG=docs/logs/ba2-guest.log python3 docs/tools/qtests.py
python3 docs/tools/repeat_final.py --runs 2 --output-dir build/ba2-reuse
cmake --build src/fs/test/build --target file_io_test inode_test -j4
./src/fs/test/build/file_io_test
./src/fs/test/build/inode_test
```

`piotest --truncate` 覆盖 8 KiB 文件的部分缩小、增长零填充、共享映射清零、路径 `truncate`、游标保持、只读/目录/管道/负长度/超限错误，以及最终 unlink 回收。当前四核 QEMU 输出 `TRUNCATE: OK`，并与 `USERTESTS`、`MMAPTEST`、`GETDENTS64`、`POSITIONED_IO`、`FILE_SYNC`、`STATFS` 一起通过；同一镜像连续两轮结果为 `runs=2`, `failures=[]`。宿主 `file_io_test`、`inode_test` 也通过。

原始证据：[构建](logs/ba2-build.log) · [QEMU 串口](logs/ba2-guest.log) · [门禁输出](logs/ba2-qtests-output.log) · [复用汇总](logs/ba2-repeat-summary.log) · [复用第 1/2 轮](logs/ba2-repeat-run-01.log) · [复用第 2/2 轮](logs/ba2-repeat-run-02.log)。

### BA8：`O_SYNC` / `O_DSYNC`

普通文件的每次写入在 `file.c` 中以日志事务分块写入，并在 syscall 返回前等待 `bcache.end_op()` 完成 checkpoint。因此 `O_SYNC` 和 `O_DSYNC` 在本课程块设备模型中与普通写入具有同样的写后提交保证；二者不会触发冗余的第二次刷盘。`openat` 现在接受并保留这两个状态标志，`F_GETFL` 对 dup/fork 共享的 open-file description 返回一致值，`F_SETFL` 修改 append/nonblock 时保留同步标志。未实现的 `O_ASYNC` 仍明确返回 `EINVAL`。

`piotest --sync-flags` 创建 `O_SYNC` 文件，检查标志、dup 后共享状态、定位写和 append 标志修改；随后以 `O_DSYNC` 打开并写入，关闭后重新打开读回已提交内容。当前四核 Final 输出 `SYNC_FLAGS: OK`，并通过同一轮的官方 usertests/mmaptest、BA1/BA2/BA3/BA5/BA7/BA9 检查。证据：[构建](logs/ba8-build.log) · [QEMU 串口](logs/ba8-guest.log) · [门禁输出](logs/ba8-qtests-output.log)。

### BA4：`getcwd`

AArch64 syscall 17 从进程的 cwd inode 开始沿目录内 `..` 反向查找父 inode，再在父目录中按 inode 号找到真实名称，反转组件后生成绝对路径。根目录结果为 `/`。实现不依赖 cwd 打开时缓存的路径字符串，因此同一 cwd inode 的目录关系是唯一来源；如果 cwd 已从父目录删除，返回 `ENOENT`。路径太长时返回 `ERANGE`，零长度返回 `EINVAL`，无效用户输出区返回 `EFAULT`。

`piotest --cwd` 在真实 guest 中验证 `/`、三级嵌套路径 `/ba4-a/b/c`、小缓冲区、坏输出指针及删除 cwd 后的错误行为，并清理测试目录。当前四核 QEMU Final 输出 `GETCWD: OK`，同一镜像再连续两轮均通过；镜像仍保留官方 `usertests` 大文件写入所需空间（mkfs 初始占用 858/1000 块）。证据：[构建](logs/ba4-build.log) · [QEMU 串口](logs/ba4-guest.log) · [门禁输出](logs/ba4-qtests-output.log) · [2 轮复用汇总](logs/ba4-repeat-summary.log) · [第 1/2 轮](logs/ba4-repeat-run-01.log) · [第 2/2 轮](logs/ba4-repeat-run-02.log)。

### BA6：原子 `renameat`

`renameat`（AArch64 38）位于独立的 `src/kernel/sysrename.c`，负责解析两个 dirfd/路径并以单个日志事务提交目录项、链接计数和目录 `..` 更新。拆分后 `sysfile.c` 保留普通 fd/file syscall 路径，rename 锁序和路径验证集中在模块内。全局可睡眠 `rename_lock` 串行化 rename 操作；涉及的两个父目录按 inode 号排序加锁，随后才锁源/目标 inode。所有类型、目标目录非空、路径组件、父目录存活和祖先循环检查都在修改前完成。日志事务尚未提交前，其他路径查找受父目录锁保护，不会观察到 rename 的中间目录状态。

- 不存在目标时，先写入目标项再移除源项；同目录且目标不存在时直接改写源槽，避免满目录 rename 因临时需要额外 slot 而错误失败。
- 覆盖目标时，在目标槽写入源 inode，再移除源槽；被替换的普通文件链接数减一，空目录目标的链接数归零并在最后一次引用关闭时回收。
- 移动目录到另一父目录时更新 `..`，旧父目录子目录计数减一，新父目录计数加一；覆盖空目录时新父目录计数净变化为零。同目录目录覆盖只减一个子目录计数。`getcwd` 每次从当前 inode 解析父目录关系，因此 cwd inode 被移动后会得到新路径。
- 拒绝 `.`/`..`、root、类型不匹配、非空目录目标和把目录移动到自身后代；两个名字若指向同一 inode 则成功 no-op。每次 rename 只使用一个课程日志事务，没有把可见的目录变更拆成多个提交。

#### BA6 实测

`piotest --link-fixture` 复用 BA5 的文件/dirfd 用例，额外验证坏 old/new dirfd、两类文件/目录目标不匹配、同 inode no-op、跨目录普通文件 rename、覆盖普通文件、源路径缺失；目录用例验证当前 cwd 跨父移动后 `getcwd` 变化、`..` 与父目录 `nlink`、祖先循环拒绝、同路径 no-op、非空目录拒绝、覆盖空目录以及随后可清理父目录。Final harness 只有 guest 输出 `piotest: rename replacement, nonempty target, cycle and parent links OK` 才打印 `RENAMEAT: OK`。

当前四核 QEMU 回归包含 `USERTESTS: OK`、`LINKAT: OK`、`RENAMEAT: OK`、`GETCWD: OK`、`TRUNCATE: OK`、`SYNC_FLAGS: OK`、`FILE_SYNC: OK`、`STATFS: OK`；同镜像连续两轮 `runs=2`, `failures=[]`。镜像由统一用户程序清单重建，`mkfs` 初始占用 858/1000 块，仍满足官方大文件写入测试。证据：[配置](logs/ba6-configure.log) · [构建](logs/ba6-build.log) · [QEMU guest](logs/ba6-guest.log) · [门禁输出](logs/ba6-qtests-output.log) · [复用汇总](logs/ba6-repeat-summary.log) · [逐轮日志](logs/ba6-repeat-run-01.log) / [第 2 轮](logs/ba6-repeat-run-02.log)。

**待补的验收证据：** 目前是 guest 正常成功/失败语义和同镜像重复运行；尚未对 rename 事务各 WAL 写入切点注入掉电并重启核对旧态/新态，也未做最大 distinct-block 预算的专项计数。这项仍保持 `IN PROGRESS`，不能仅凭单事务结构宣称崩溃恢复测试完成。

### BA10：FD 耗尽时避免文件系统副作用

`openat` 现在在进入 create/truncate 事务前，先取得全局 `File` 槽与进程 fd 槽；任一资源耗尽时不触碰路径。后续路径解析、创建、`O_EXCL`、类型校验失败统一撤销预留 fd，并通过 `file_close(FD_NONE)` 回收到全局空闲栈。尤其是满 fd 表下 `O_TRUNC` 不再先截断旧内容再报 `EMFILE`，满表 `O_CREAT` 也不会留下新 inode/目录项。

`piotest --fd-exhaust` 打开现存文件填满进程 fd 表，再尝试对原文件 `O_TRUNC` 和创建新路径；两者均返回 `EMFILE`，旧文件大小与内容保留、新路径仍不存在。随后关闭全部已开 fd，重新打开并读取 `keep` 验证资源可恢复。当前四核 Final 输出 `FD_ROLLBACK: OK`，同镜像连续两轮通过。证据：[构建](logs/ba10-build.log) · [guest](logs/ba10-guest.log) · [门禁](logs/ba10-qtests-output.log) · [复用汇总](logs/ba10-repeat-summary.log)。

### BA3：在共享映射仍存活时同步文件（2026-12-25，main 工作区）

**用途**：程序通过 `MAP_SHARED` 更新文件之后，可以用 `fsync(fd)` 或 `fdatasync(fd)` 主动提交修改，继续使用原有映射。普通 `pread` 会叠加内存中的共享页，所以只在同一次启动中读回新值，无法证明数据已经写入镜像。

**实现**：`src/kernel/sysfile.c` 通过 musl 的 AArch64 82/83 号调用进入 `sync_fd`。普通文件的只读、只写和读写 fd 都可以同步，游标不变。无效 fd 返回 `EBADF`，管道、控制台和目录返回 `EINVAL`。文件系统没有独立的时间戳写回；数据、块映射和必要的 inode 元数据在同一日志事务提交，两种调用提供相同保证。

1. `io_lock` 等待该 inode 上先前的普通写入和解除映射写回完成。`write/pwrite` 返回前已等待 `bcache.end_op`，没有驻留共享页时无需再写盘。
2. `src/kernel/paging.c` 的 `shared_pages_sync` 按 inode 查全局共享页，覆盖其他进程建立的映射。取出页地址后释放注册表自旋锁再执行 I/O；解除映射也要先取 `io_lock` 才能撤掉最后一个引用。锁序见 [接口说明](FINAL-INTERFACES.md)。
3. `writeback_page` 与解除映射共用。每次事务最多处理四个 512 字节数据块，按锁内 EOF 裁剪；逐块与未叠加共享页的 `inodes.read` 比较，只写不同的块。这样同步干净的稀疏文件无需分配块。若定位写使页尾填充变为文件内的空洞，`src/fs/file.c` 先清掉这段驻留内容，避免下次同步把旧填充写回。
4. 显式同步遇到 `ENOSPC` 保留映射供重试。解除映射时没能写回的错误保存在内存 inode 上，由下次能够完成当前写回的同步调用报告一次。`src/fs/block_device.c` 记录 VirtIO 请求失败并停止后续磁盘写，避免发布不完整的日志或清掉恢复所需的日志头；同步返回 `EIO`，直到重启。此时需要重新挂载恢复，已解除映射的未写回字节不能靠重试找回。

**实测**：基线 `d300e0d` 加当前工作区，WSL2 原生目录，GCC 13.3.0、CMake 3.28.3、Ninja 1.11.1、QEMU 8.2.2 `virt` / Cortex-A72 × 4 / 4 GiB。复用 `piotest`，集中输出失败行号后静态程序为 21,632 字节，初始镜像使用 850/1,000 块。Final **10/10** 标记通过，含 `FILE_SYNC: OK`。测试在基础回归停止后复制一份 raw 镜像，在副本上串行启动三次：

| 阶段 | 检验及结果 |
|---|---|
| 第一次启动，`--sync` | 删除仍打开的文件并填满真实磁盘。已有数据块可同步；修改空洞得到 `ENOSPC`，释放空间后能重试。另验证解除映射的延迟错误、游标和 fd 类型。 |
| 同次启动，`--sync-prepare` | 先 fork，再由父进程建立共享映射并关闭原 fd；无该映射的子进程通过独立只读 fd 调用 `fsync`。另一个文件用偏移 4096 的映射调用 `fdatasync`。同步后分别改写为 `X`，在程序等待输入时强制停止 QEMU，排除 `munmap` 和进程退出代为写回。 |
| 第二次启动，`--sync-io-error` | `blkdebug` 在 MBR 第二分区的首个日志数据扇区（本轮 133123）注入一次写错误。干净页同步未触发写入；改写后设备返回 `status=1`，两个同步调用及随后的定位写、删除均返回 `EIO`。 |
| 第三次启动，`--sync-check` | 逐字节核对两个 8,175 字节的文件，包括页边界、间接块、私有映射隔离、稀疏扩展和 EOF。保留了已同步的 `F`、`D`，没有后来的 `X` 或失败的 `?`。删除文件后，块位图和有效 inode 号集合与副本启动前完全相同：853 块、15 个 inode。 |

从 `os-kernel/` 按上方 BA1 的三条 CMake 命令构建，再运行：

```sh
sha256sum build/src/kernel8.elf build/boot/sd.img
QTEST_GUEST_LOG=docs/logs/ba3-guest.log python3 docs/tools/qtests.py
```

[串口原文](logs/ba3-guest.log) · [三次启动片段](assets/ba3-sync.png) · [回归与回收结果](logs/ba3-output.log) · [首次启动前哈希](logs/ba3-hashes.log) · [宿主机 UBSan 摘要](logs/ba3-mock.log)（`file_io_test`、`file_table_test`、Lab5 23 项、Lab6 8 项、`cache_crash_test` 22 个写入点）。

**保证范围**：驱动未协商 `VIRTIO_BLK_F_FLUSH`。本轮验证的是课程块设备模型下日志提交、写请求完成及 QEMU 重启读回，不代表宿主机断电后硬件写缓存也已持久化。多事务同步不是整文件原子快照；并发修改同一字节需由应用同步。

### BA9：让 musl 程序直接遍历目录（2026-12-25，main 工作区）

**本项结果：实现已在当前工作区通过四核 QEMU 验证。** 基线为 `d300e0d` 加工作区修改；这里记录 BA9 的实测结果，发布提交的 G04 全套验收仍按 `FINAL-VALIDATION.md` 单独记录。

课程 Final §8 允许自选系统组件扩充。这里按 `spec.md` §6 的 BA9 实现目录流接口。原 `ls` 直接读取磁盘上的 `DirEntry`，通用 musl 程序仍无法使用 `readdir()`。本项的验收路径是 `ls → opendir/readdir → getdents64 (AArch64 61) → file_getdents64 → inodes.read`。

- **记录格式**：磁盘每槽 16 字节；用户记录的 `d_name` 从偏移 19 开始，含结尾 NUL 后按 8 字节对齐，填充清零。目录槽不存类型，持有目录锁时通过 `inode_type()` 读取缓存中的 inode 表，返回 `DT_DIR`、`DT_REG` 或 `DT_CHR`。这样遍历 `.` / `..` 不会再对本目录或父目录加 inode 锁。`ls` 用 `fstatat(dirfd(dir), name, ...)` 查大小等元数据，无需拼接路径。
- **续读**：`d_off` 记录下一槽的磁盘字节位置，`d_reclen` 记录本条用户记录长度。用 inode 锁串行化 `read/getdents64/lseek` 的共享偏移；跳过已删除槽。首条放不下返回 `EINVAL`，已有完整记录则短读，未装下的记录留待下次。EOF 返回 0。用户输出区在加锁前检查并处理 COW。
- **实测进展**：WSL2 原生目录、四核 QEMU `virt`。修复已有的 `shared_page_get` 前置声明和内核引入 `<sys/wait.h>` 的声明冲突后，首次启动停在 `icode proc activated`。启动页缺少 section，`user_strlen` 无法读取 `/init`；为该页登记只读可执行区间后已进入 shell，`usertests`、`mmaptest` 通过。
- **集成发现**：独立 `dirtest` 的原始系统调用、空槽、错误返回、dup/fork、跨页 COW 和旧目录 `read` 已在 QEMU 通过。首次 `opendir()` 返回 `EINVAL`，`ls` 同样报 `cannot open .`。musl 用 `AT_PAGESZ` 初始化分配器页大小，而 Exec 原先只提供 `AT_NULL`；在启动栈补入 `AT_PAGESZ=4096` 后，56 个最长合法文件名跨过 musl 的 2048 字节缓冲区，`readdir/telldir/seekdir/rewinddir` 实测通过。
- **容量检查**：直接安装静态链接的初版 `dirtest` 后，`mkfs` 显示已用 863/1000 块，仅余 137 块，不足以运行原 `usertests` 的 140 数据块大文件检查。测试改用 `puts` 和定长名称，单独以 `-Os` 编译，避免链接整套格式化输出代码。精简版为 25,968 字节；加入复用测试目录的入口后为 30,064 字节，初始占用 822/1000 块。`src/user/CMakeLists.txt` 统一注册程序，`boot/CMakeLists.txt` 直接取同一清单安装到镜像。
- **生命周期**：创建目录时 `nlink=2`（父目录项和 `.`），原 `AT_REMOVEDIR` 只减一次，最后关闭也无法回收。现在删除空目录时清除这两个链接，已打开的 fd 持有 inode 引用直到关闭。`dirtest` 在删除和最后一次 `close` 之间检查 `st_nlink`。宿主机 `file_io_test`、`file_table_test`、`inode_directory_test` 已通过。
- **回归脚本发现**：缩小镜像后的首次综合回归中，`ls` 已正确列出新目录和文件，但末尾 Console 断言失败。当前分支的 `cat` 消费一次 Ctrl+D 后会返回提示符，原脚本却期待同一次 EOF 同时退出 shell。按 `spec.md` §5 的一次性 EOF 约定，脚本现在分别向 `cat` 和 shell 发送 Ctrl+D，并在重启后再次用 `ls` 枚举新目录。

#### 复现与证据

在 WSL2 原生文件系统的 `os-kernel/` 下构建和运行：

```sh
cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0
cmake --build build --target libc -j8
cmake --build build --target image -j8
QTEST_GUEST_LOG=docs/logs/ba9-guest.log python3 docs/tools/qtests.py
python3 docs/tools/repeat_final.py --runs 2 --output-dir build/ba9-reuse
```

也可在 guest shell 单独运行 `dirtest`，它创建并清理 `ba9-dir`。自动回归使用 `dirtest --fixture qt-dir-<本轮标识>` 复用先前由 `mkdir` 创建、`ls` 验证过的空目录；结束时再次 `ls`，验证删除槽不可见且后面的普通文件仍可见。这样可避免重复使用镜像时每轮额外遗留一个目录块。

| 验证 | 实际结果 | 原始证据 |
|---|---|---|
| `dirtest` 原始调用 | 24/32/40 字节记录和填充、首条过小与短读重试、连续 EOF、无效 fd、普通文件、只读/空指针、错位游标、跨页 COW、旧 `read` 通过 | [串口](logs/ba9-guest.log) |
| musl 与 `ls` | 56 个 13 字节文件名，跨缓冲区完整枚举；`telldir/seekdir/rewinddir`、独立打开、目录/文件/字符设备类型及删除检查通过 | [串口片段](assets/ba9-dirtest.png) |
| Final 回归 | 首次启动 7/7 标记通过；同一镜像再运行 2 轮，2/2 通过 | [首次](logs/ba9-output.log) · [复用](logs/ba9-reuse.log) |
| 资源回收 | 在上述镜像再次启动，连续两次执行无参数 `dirtest`，再运行 `ls /dirtest`。启动前和停止后读取 MBR 第二分区，比较超级块指定的块位图与有效 inode 号集合，二者逐项相同：828 个已分配块、17 个有效 inode | [生命周期](logs/ba9-lifecycle.log) |
| 宿主机回归 | Lab6 `inode_test` 8 项通过，`file_io_test`、`file_table_test`、`inode_directory_test` 通过 | [Mock](logs/ba9-mock.log) |

构建环境：WSL2、AArch64 GCC 13.3.0、CMake 3.28.3、Ninja 1.11.1、QEMU 8.2.2，`virt` / Cortex-A72 × 4 / 4 GiB。首次启动前的 SHA-256：`kernel8.elf` 为 `49c0f6489db7bbbae0226b64dc2e1a2f67c8bbd28e27756ddc59fe1f42832a7c`，`sd.img` 为 `da3c07a0364935f20eefe6121cf800b1ab7726b9f849658063b00332e242c017`。

边界：单次调用持有目录锁。两次调用之间若有其他进程修改目录，按槽位续读，不提供跨调用快照。文件名仍受课程磁盘格式的 13 字节有效长度限制。

### BA5：硬链接 `linkat`

BA5 为普通文件提供 Unix 硬链接：新目录项直接指向原 inode，不复制数据；两个名字的 `st_ino` 相同，修改任一名字都能从另一个名字读到。实现位于 `src/kernel/sysfile.c` 的 `linkat`（AArch64 37），使用一次日志事务同时提交目标目录项和源 inode 的 `num_links`。

实现边界如下：只接受 `flags == 0`；绝对路径忽略 dirfd，相对路径要求 dirfd 是目录；目录不能被硬链接；目标重名、无效 fd、无效 flags、超长组件和链接计数耗尽均在修改前返回错误。`unlinkat` 已按链接数保留 inode，最后一个目录项删除且没有打开引用时才回收数据块和 inode。

guest 用例复用已有的小型 `piotest`，通过 `--link-fixture` 直接调用 `linkat`，覆盖跨目录 dirfd、同 inode/nlink、别名写入可见、重复目标、目录源拒绝、flags 拒绝、坏 dirfd、删除原名后的继续访问以及最终目录/inode 回收。Final 回归新增 `LINKAT: OK` 标记。

本轮 WSL2 原生目录四核 QEMU 实测：`USERTESTS`、`MMAPTEST`、`SHELL_IO`、`FILESYSTEM_SMOKE`、`DEVICE_FILE`、`LINKAT`、`CONSOLE_EOF`、`GETDENTS64`、`POSITIONED_IO` 全部通过。原始证据为 [`ba5-guest-final.log`](logs/ba5-guest-final.log)、[`ba5-qtests-final.log`](logs/ba5-qtests-final.log) 和 [`ba5-build.log`](logs/ba5-build.log)；`kernel8.elf` SHA-256 为 `474a9d720381fb35d22ebe0c6a8bf6eca20c351198ad2a17b57e6ff176e5c08b`，`sd.img` SHA-256 为 `5110ceed90b9d7305d624af0967597c814deb545131b2d2b9e5627510abd1ce3`。

## Bonus B — VM mapping

BB1 `mprotect`; BB2 `msync`; BB3 shared anonymous backing objects; BB4 per-process hole allocator; BB5 shared file dirty/coherence; BB6 `madvise(MADV_DONTNEED)`; BB7 VM/fault/page statistics; BB8 guard/NX/permission behavior.

## Bonus C — observability and tools

Versioned stats ABI, `getppid`, constrained `kill`, monotonic `nanosleep`, process/VM/FS/block snapshots, and real guest `ps`, `kill`, `sleep`, `free`, `vmstat`, `df`, `iostat`, `pwd`, `rm`, `touch`, `wc`, `mv`, `ln` tools.

BA1、BA2、BA3、BA4、BA5、BA7、BA8 和 BA9 的工作区证据见上；其余项目按各自的实现与验证进度记录。
