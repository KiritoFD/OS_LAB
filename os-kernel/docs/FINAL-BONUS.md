# 自选扩展验证清单

本轮使用 `main` 源码 `ee2c6ec`。表中四核证据来自[扩展串口](logs/final-main/ee2c6ec/extended/run-01.guest.log)和[退出状态](logs/final-main/ee2c6ec/extended/run-01.log)。完整命令见[验证记录](FINAL-VALIDATION.md)。三个方向共用课程自选分值。

| 功能 | 代码与试验 | 本轮观察 |
|---|---|---|
| BA1 定位 I/O | sysfs_bonus.c、piotest --fixture | 跨页 COW、共享偏移、64 位边界、并发写、短写、映射双向一致通过。 |
| BA2 截断 | paging.c 的 shared_page_truncate、piotest --truncate | 尾页清零、整页 SIGSEGV、再增长读零通过。 |
| BA3 同步 | fs-shared-fsync-inode、fs-shared-fsync-enospc | inode 范围同步和 ENOSPC 重试通过；[双核重启](logs/final-main/ee2c6ec/sync/check.log)检查 fsync、fdatasync、私有页及 EOF。 |
| BA4 当前目录 | getcwd、piotest --cwd | 深层、短缓冲、删除后 ENOENT、改名追踪通过。 |
| BA5–6 链接与改名 | sysfs_bonus.c、piotest --link-fixture | 硬链接、覆盖、非空目录、环、父目录别名、脱离目录树的 dirfd、重启后新旧名称检查通过。 |
| BA7 空间统计 | cache.c、inode.c、piotest --statfs | 空闲块、最后一个 inode、硬链接最后关闭、并发目录记账与回收通过。 |
| BA8 同步标志 | sysfile.c、piotest --sync-flags | 追加及非阻塞标志变化不会清除既有同步模式。同步边界为课程日志提交。 |
| BA9 目录流 | getdents64、dirtest | 记录对齐、类型、偏移、失效目录及 musl 遍历通过。 |
| BA10 描述符 | fdtest、piotest --fd-exhaust | EMFILE 下打开失败不会提前截断或创建文件，释放后可继续使用。 |
| BA11 资源回收 | oomtest、[缓存冷分配](logs/final-main/ee2c6ec/host.log) | 5 项 Guest 故障和 Host Mock 冷分配重试通过。联合压力未运行。 |
| BB1–4 权限与对象 | paging.c、mmaptest | VMA 分割 OOM 回滚、共享匿名、空洞重用及 msync 重启读回通过。 |
| BB5–6 脏页与丢弃 | shared_page_truncate、mmaptest、fs 组 | EOF、共享写回、DONTNEED、重试及别名生命周期定向检查通过。直接到间接边界日志预算为 7/10。 |
| BB7–8 观测与隔离 | vm_page_allocation_experiment、vm_memory_boundary_checks | 64 MiB 预约、稀疏触页、fork/COW 增量依次为 0、5、13 次帧分配，含页表。保护页与执行权限异常由子进程触发。 |
| BC 观测及工具 | tools/main.c、proctest --functional、piotest --tool-errors | ps、kill、sleep、free、vmstat、df、iostat、pwd、rm、touch、wc、mv、ln 正常路径通过。13 项参数错误返回 2，两项操作失败返回 1。 |

## 证据边界

`aad717e` 中 write、四种 rename、create、unlink、link、truncate 共九组 WAL 切点以及五组性能配对结果保存在[历史目录](logs/final-verify/20261226T064246Z-release/)。本次对新实现检查正常提交后的重启状态，没有逐个重做 WAL 中途断电。

Host 测试令动态分配持续失败时通过 384 个共享备用槽取得缓存块与 WAL 对象。备用槽耗尽且无可淘汰块、持续设备故障及所有并发组合不在本次证明范围内。没有把教学块设备的同步提交外推到实体磁盘掉电。
