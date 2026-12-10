# 可靠性修复 11：普通文件大块 I/O 的受限缓冲区分块

日期：2026-11-29。修复前基线：提交 `7a8fc2f` 的 `src/fs/file.c`；修复：当前工作树。所有编译和测试均在 WSL2 Ubuntu 24.04 原生目录 `/root/OS_LAB-inode-index-work` 中完成，QEMU raw 镜像保持串行访问。本轮修复功能缺陷，不宣称性能提升。

## 问题与根因

普通文件 `file_read()` 和 `file_write()` 原先按 `MIN(剩余请求, PAGE_SIZE)` 申请内核缓冲，并让 inode 层按同样大小处理。小对象分配器 `kalloc()` 明确拒绝 `size == 0 || size > PAGE_SIZE / 2` 的请求，见 `src/kernel/mem.c:150-153`。因此大于 2048 字节的请求会申请 4096 字节并返回 `-ENOMEM`，不可能按原路径完成；官方测试没有覆盖文件描述符这一层，因而没有暴露此缺陷。

新增独立测试使用与内核契约一致的严格分配器，直接执行真实的 `file_read()`、`file_write()` 和 inode 层，只替换用户地址复制与设备相关依赖。对修复前 `7a8fc2f:src/fs/file.c` 构建同一测试，首个 1 字节写入虽可完成，但缓冲容量策略断言失败，测试以退出码 1 报告未使用受限缓冲；大于 2 KiB 的分配失败由上述内核契约直接确定。恢复修复后，包括 4097 和 10000 字节在内的全部用例通过。完整对照见 [基线失败与恢复日志](logs/file-io-baseline-failure.log)。

## 设计与不变量

`file.c` 新增 `FILE_IO_CHUNK = PAGE_SIZE / 2`，每次非零普通文件 I/O 只申请一次 2048 字节缓冲，循环复用到请求结束。每轮最多向用户地址复制或从 inode 读写 2048 字节；写路径每轮仍建立独立 `OpContext`，不跨轮合并事务，也不改变缓存提交、WAL、checkpoint 或恢复协议。

一次 2048 字节写入最多涉及四个 512 字节数据块，加 bitmap、间接块和 inode 元数据后仍低于 `OP_MAX_NUM_BLOCKS=10`。设备文件、管道、inode 锁和文件偏移的既有路径不变。

- 零长度普通文件读写不申请缓冲并返回 0；负长度、不可读或不可写描述符仍按原契约拒绝。
- 分配失败返回 `-ENOMEM`，不改变文件大小或偏移。
- 首次 `copyin`/`copyout` 失败返回 `-EFAULT`；若先前已有块成功，则返回已成功字节数，偏移和文件大小只推进到该位置。
- inode 返回短读或短写时立即停止，不继续消费用户缓冲；EOF 返回 0 且不推进偏移。
- `O_APPEND` 在循环前根据当前 inode 大小设置起点，跨块写入保持原前缀。
- 每条返回路径都释放唯一缓冲，包括错误和短 I/O；不会因分块重复分配。

## 正确性验证

新增 `src/fs/bench/file_io_test.cpp`，官方 `src/fs/test/inode_test.cpp` 与 `cache_test.cpp` 保持未修改。覆盖大小 0、1、2047、2048、2049、4095、4096、4097、10000 的完整写入和读回；每次非零操作恰好分配并释放一次 2048 字节缓冲。另覆盖请求超过 EOF 时的短读、EOF 零读、零长度写、3000 字节后以 `O_APPEND` 追加 5000 字节、首个和第二块用户复制失败、读写缓冲分配失败及失败后的恢复；写路径的短写停止条件由代码审查确认，本轮未单独构造磁盘耗尽场景。

测试在 `-fsanitize=undefined -fno-sanitize-recover=all` 和 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下连续运行 20 次，汇总 `runs=20 failures=0`，见 [重复日志](logs/file-io-repeat.log) 和 [UBSan 日志](logs/file-io-ubsan.log)。同一次严格 UBSan 验证还通过官方 inode 八项、官方缓存 23/23、22 点掉电注入和 inode 写入同步合并测试。

`file_io_test` 已加入 `docs/tools/verify_all.sh`，`scripts/file_io_repeat.sh` 可独立重复运行。最终完整串行门禁结果见 [完整门禁日志](logs/file-io-full-gate.log)。

## 边界

本轮只修复文件描述符层与 `kalloc()` 容量不匹配的问题，不扩大分配器上限，也不改变 inode 层允许的单次事务大小。大于 2 KiB 的用户请求现在会分成多个已有边界内的事务，因此崩溃可见性以每个已提交块为准，而不是承诺整个请求原子提交。测试通过用户复制 stub 验证 `-EFAULT` 语义，未在真实缺页环境下测量跨页复制行为；QEMU Final 回归负责覆盖系统集成路径。
