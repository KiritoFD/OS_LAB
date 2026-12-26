# LabFinal Coverage Matrix

## 2026-12-26 · main / `ee2c6ec`

[课程评分表](24300240055-final.md) · [扩展逐项记录](FINAL-BONUS.md) · [G00–G11 与复现命令](FINAL-VALIDATION.md)

| 本轮项目 | 对应实现和检查 | 结果 |
|---|---|---|
| C-FD、C-SHELL、C-CON、C-PIPE | file.c、sysfs_bonus.c、sh、console、pipe；usertests、命令读回、端点 EOF 与编辑 | [单核官方 PASS](logs/final-main/ee2c6ec/official-guest.log) |
| C-FORK、C-EXEC、C-VM、C-MMAP | proc.c、exec.c、paging.c；envcheck、section_fork_test、mmaptest、heap_test | [官方 PASS](logs/final-main/ee2c6ec/official-qtests.log) |
| BA、BB、BC | 13 组 42 个注册用例，独立工具、目录、文件及进程检查另计 | [四核定向 PASS](logs/final-main/ee2c6ec/extended/run-01.guest.log) |
| D21 事务与锁 | 父目录别名拒绝、顺序加锁、统一命名空间锁，跨目录替换、ENOSPC 及日志预算通过 | PARTIAL，未穷举锁交错和多资源耗尽 |
| D24 镜像 | 私有副本起点与源镜像哈希相同，复用时两阶段哈希相接，源镜像未被写入 | [双核 PASS](logs/final-main/ee2c6ec/sync.log) · [负例 PASS](logs/final-main/ee2c6ec/harness.log)，不含长矩阵 |
| D26 分配失败 | pipe、fork、Exec、缓存、共享页及 VMA 分割回滚，Host 冷缓存备用槽 | [定向 PASS](logs/final-main/ee2c6ec/host.log)，未穷举分配点 |
| D27 证据 | 课程报告引用源码提交、镜像、日志、截图与失败记录 | [归档索引](FINAL-VALIDATION.md) |
| D28 生命周期 | piotest、mmaptest 与 fs 组一致要求完整越界页 SIGSEGV，增长后读零 | [四核 PASS](logs/final-main/ee2c6ec/extended/run-01.log) |

## 历史缺陷与测试出处

下表 D01–D28 保留原始关闭依据，表内的状态只对应所列版本。本轮更新以上表为准。

## Historical release-commit guest evidence

The following evidence is inherited from an earlier candidate and is not a
pass claim for the pending current-source release profile.

Commit `dcd3094be4b622d9d1ad2b469e09ab05d0bcb426` was built in native WSL with
separate official and 4096-block extended images. The exact logs are under
`docs/logs/release-20261222T220017Z-1e466a3/`:

- official QEMU: all base Final markers PASS;
- extended QEMU: all base markers, ABI/FD/path/I/O/pipe/VM/proc/Exec/course/FS/
  poll/tools families PASS; pressure testing is excluded by explicit user direction;
- process/Exec probe: PASS, including Lab2 20/20;
- every guest marker was emitted by the guest runner and checked by the host
  protocol. These results cover the registered matrix below, not the separate
  release-scale G05–G10 requirements.

## 历史课程项目与用例出处

Original-test source preservation is audited in `FINAL-ORIGINAL-TESTS.md`. The following rows refer to their original commits.

| ID | Requirement | Source owner | Test family/case | Log | Commit | Status |
|---|---|---|---|---|---|---|
| C-FD | File table, path, device, close/chdir | A3 | FD1/FD2/FD3 + official usertests | `head-9ae6b9e-20261223T112402Z/` | `9ae6b9e` | PASS: official and extended cases, including D13/D14 |
| C-FORK | fork/COW/context/fd/cwd | A2/A1 | Proc + VM fork families | `head-9ae6b9e-20261223T112402Z/extended-cpu4-guest.log` | `9ae6b9e` | PASS for registered suite |
| C-EXEC | ELF/argv/envp/stack/CLOEXEC/rollback | A2 | Exec/exectest/execprobe | `head-9ae6b9e-20261223T112402Z/extended-cpu4-guest.log` | `9ae6b9e` | PASS for registered suite |
| C-SHELL | init/sh/cat/mkdir/redirect/pipeline | A4 | Shell/Tools | `head-9ae6b9e-20261223T112402Z/{official,extended-cpu4}-host.log` | `9ae6b9e` | PASS for registered suite |
| C-CON | Console editing/EOF/device I/O | A4 | Console PTY family | `head-9ae6b9e-20261223T112402Z/ipc-guest.log` | `9ae6b9e` | PASS for registered suite |
| C-PIPE | Pipe endpoints/blocking/nonblocking/atomicity | A4 | Pipe/poll family | `head-9ae6b9e-20261223T112402Z/extended-cpu4-guest.log` | `9ae6b9e` | PASS for registered suite |
| C-VM | sbrk/lazy/COW/permissions | A1 | VM1/VM2 | `head-9ae6b9e-20261223T112402Z/{official,extended-cpu{1,2,4}-guest}.log` | `9ae6b9e` | PASS for registered suite |
| C-MMAP | mmap/munmap/private/shared/fork | A1/A3 | VM3 | `head-9ae6b9e-20261223T112402Z/{official,extended-cpu{1,2,4}-guest}.log` | `9ae6b9e` | PASS for registered suite |

## 历史 D01–D28 记录（本轮 D21、D24、D26–28 的结果见页首）

| ID | Owner | Required closure evidence | Status |
|---|---|---|---|
| D01 | A1 | Lazy user buffer read/write/readv/writev/pipe/exec succeeds | PASS on exact commit `3b869f1`, CPUs 1/2/4: `head-3b869f1-final-20261224T053456Z/extended-cpu{1,2,4}-guest.log` |
| D02 | A1 | Invalid copyout cannot create an unowned mapping; Exec build path separate | PASS on exact commit `3b869f1`: invalid cross-page copyout leaves sentinel prefix/page count unchanged; Exec success/failure remains covered (`head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log`) |
| D03 | A1 | Unified VA/permission/overflow/NX checks | PASS on exact commit `e76e118`: exact heap break, USER_TOP-crossing buffers/mmap, RO/PROT_NONE buffers, raw length overflow, fd permissions, NX, RO write fault isolation and `msync` flag/range errors (`head-e76e118-20261224T084349Z/extended-guest.log`) |
| D04 | A4 | Ctrl-D event consumed; shell resumes | PASS |
| D05 | A4 | CRLF, ring wrap, full ring and long-line cases | PASS on exact commit `3b869f1`: `head-3b869f1-final-20261224T053456Z/ipc-guest.log` |
| D06 | A4 | Pipe short read returns available bytes | PASS on exact commit `3b869f1`: buffered-EOF requests five bytes with four buffered and returns four before EOF (`extended-cpu4-guest.log`) |
| D07 | A4 | Small pipe writes atomic/all-or-nothing | PASS |
| D08 | A4 | Wait/wakeup close race and no lost wakeups | PASS on exact commit `3b869f1`: blocked empty reader and full-pipe writer both wake on endpoint close (`head-3b869f1-final-20261224T053456Z/ipc-guest.log`, `IPC_CLOSE_WAKE: OK`) |
| D09 | A3 | Closed in-range F_DUPFD/F_DUPFD_CLOEXEC returns EBADF | PASS |
| D10 | A2 | wait4 ABI, pid selection, WNOHANG, status and ECHILD/EFAULT | PASS on exact commit `3b869f1`: `head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log` |
| D11 | A4 | poll/ppoll events, readiness, timeout, count and invalid fd | PASS on exact commit `3b869f1`: extended CPU4 guest and IPC guest logs |
| D12 | A4 | ioctl invalid request returns error; winsize output validated | PASS on exact commit `3b869f1`: extended CPU4 guest and IPC guest logs |
| D13 | A3 | F_GETFL access mode and shared OFD state are correct | PASS on exact commit `3b869f1`: child `F_SETFL` through dup/fork is visible through parent OFD; access mode remains `O_RDWR` |
| D14 | A3 | FD/file-table exhaustion has full rollback/no side effect | PASS on exact commit `3b869f1`: failed `open(O_TRUNC)` preserves contents; `pipe2` 0/1-slot rollback and recovery pass |
| D15 | A1 | Per-process VMA hole allocator reuses mappings | PASS |
| D16 | A1 | Untouched shared-anonymous fork pages share one backing object | PASS |
| D17 | A1/A3 | 64-bit mmap validation and fd/protection/overflow cases | PASS on exact commit `3b869f1`: length/offset overflow, USER_TOP fixed range, bad fd, flags/alignment, read-only/write-only fd permissions |
| D18 | A1 | sbrk/VMA collision and break overflow checks | PASS on exact commit `3b869f1`: overflow, underflow, fixed-VMA collision and unchanged break |
| D19 | A1/A3 | Shared file writeback/EOF/error behavior | PASS on exact commit `6ec7c9c`: mapped truncate routes, EOF-gap extension coherence, inode-wide fsync, repeated fsync dirty-state clearing, shared-file DONTNEED rearm and ENOSPC retry (`docs/logs/vm-6ec7c9c-20261224T170325Z/guest.log`) |
| D20 | A1 | VMA split OOM does not partially commit | PASS on exact commit `3b869f1`: injected failure on the second reserved split node makes both middle-page `munmap` and `mprotect` return `ENOMEM`; data and permissions remain intact and later split/unmap succeeds (`head-3b869f1-final-20261224T053456Z/extended-cpu{1,2,4}-guest.log`) |
| D21 | A3 | Transaction/inode/cache lock order under resource load | IN PROGRESS: full-disk indirect-allocation double release fixed; exact commit suite passes shared-writeback ENOSPC retry; deterministic fault-injection/lock-order matrix remains |
| D22 | A3/A4 | Device waits and pipe OFD offset behavior are safe | PASS on exact commit `3b869f1`: blocked console reader is killed while an independent writer completes; pipe OFD atomic/shared-offset coverage passes (`head-3b869f1-final-20261224T053456Z/ipc-guest.log`) |
| D23 | A5 | Harness rejects echo-only/failure/timeout/panic cases | PASS |
| D24 | A5 | Independent/reused image policies and hashes are verified | IN PROGRESS |
| D25 | A2 | Full user context/TLS/FP-SIMD isolation or documented equivalent | PASS |
| D26 | A2/A3 | OOM/ENOSPC/invalid input failure recovery | PARTIAL on exact commit `3b869f1`: five deterministic cases cover pipe2 object/page rollback with FD-count recovery, fork object/mid-page failure and recovery, Exec page-table OOM preserving the old process, cache-miss allocation reclaim, and shared-page object/page failure cleanup/refault (`head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log`). Allocation sites with no evictable cache victim and the full FS/proc failure matrix remain uncovered. |
| D27 | A5 | Reports/logs match current release implementation | IN PROGRESS |
| D28 | A1/A3 | Mapping/inode lifecycle, truncate/unlink and cache identity | PASS on exact commit `3b869f1`: stable inode identity, unlink/path recreation, truncate routes, EOF-gap coherence, fsync/ENOSPC, and resident whole-page-after-EOF PTE revocation with child fault and parent cleanup (`head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log`) |

## 历史测试索引

以下用例表保留原阶段版本和日志，当前 42 项由四核串口重新计数。

The machine-readable registry is [`docs/tools/final-test-cases.json`](tools/final-test-cases.json).
Every `finaltests` case runs in a guest child and its parent emits a result only
after `waitpid` confirms the child exit code. Guest family output includes
`GUEST_CASE`, `GUEST_FAMILY`, and `GUEST_EXIT_STATUS`; the host protocol
requires these records plus the expected case IDs.

| Family / case IDs | Requirements exercised | Implementation | Status / evidence |
|---|---|---|---|
| ABI: `abi-layout`, `stats-proc-snapshot`; boot `envcheck` | frozen AArch64 stats/proc-info layout; unknown syscall returns `ENOSYS`; versioned stats and process-info snapshots with invalid version/size/pointer/PID errors | `envcheck` boot assertion; `finaltests abi`; `src/kernel/syscall.c`; QEMU bootstrap protocol | PASS in focused current-candidate run: `final-complete-functional-check.log`; earlier standalone ABI proof: `unknown-syscall-enosys.log` |
| FD: `fd-dup-offset`, `fd-flags-closed`, `fd-limit-recovery`, `fd-append-shared-status`, `fd-ofd-shared-flags`, `fd-exhaustion-rollback` | shared/independent OFD offsets; CLOEXEC/EBADF; EMFILE recovery; shared `F_SETFL` across dup/fork without changing access mode; failed open/pipe2 rollback, output preservation and subsequent recovery | `finaltests fd` plus `fdtest` | PASS: `docs/logs/d14-closed-20261223T110856Z/guest.log` |
| Path: `path-dirfd`, `path-dot-parent` | `mkdirat/openat/unlinkat` relative-dirfd lifecycle; dot/dot-dot and directory open | `finaltests path` | PASS: exact extended guest log |
| I/O: `io-zero-length`, `io-pread-pwrite-offset` | zero-length null buffers; positional I/O without shared offset mutation | `finaltests io` | PASS: exact extended guest log |
| Pipe: `pipe-nonblock-empty`, `pipe-nonblock-full`, `pipe-small-nonblock-atomic`, `pipe-epipe`, `pipe-buffered-eof`, `pipe-invalid-flags` | EAGAIN on empty/full pipe; a 64-byte nonblocking write with only 32 free bytes must leave the 4064-byte prefix unchanged; buffered EOF, EPIPE, invalid flags | `finaltests pipe` | PASS: exact extended guest log |
| Pipe: `pipe-atomic-small` | two concurrent 64-byte writes must remain indivisible while buffer is near full | `finaltests pipe` | PASS: exact extended guest log |
| VM: `vm-anonymous-cow` | anonymous mapping zero-fill, fork isolation and munmap; course `mmaptest` also requires A1 marker for lazy buffers, cross-page preflight, mprotect, DONTNEED, msync, shared-anon fork, guard/NX, hole reuse and fixed mappings | `finaltests vm`; `qtests.py` requires `vm_bonus_test: OK` | PASS: registered cases and bonus marker observed |
| Proc: `proc-wait-status` | WNOHANG, child exit code, repeated wait/ECHILD | `finaltests proc` | PASS: exact extended guest log |
| Exec: `exec-argv-env-cloexec`, `exec-failure-preserves-fd` | argv/envp, non-CLOEXEC retention, CLOEXEC close, failed exec preserves old fd | `finaltests exec` | PASS: exact extended guest log |
| FS: `fs-unlink-open`, `fs-truncate-zero-growth`, `fs-shared-truncate-coherence`, `fs-truncate-whole-page-fault`, `fs-shared-fsync-inode`, `fs-shared-fsync-enospc` | open-unlink lifetime; `ftruncate`/`O_TRUNC`/path `truncate`; live alias shrink/regrow; descriptor extension after mapped writes beyond EOF; resident whole-page fault after shrink; unlink/path recreation isolation; inode-wide `fsync`; `ENOSPC` retry | `finaltests fs`; `mmaptest`; focused `piotest` | PASS for registered cases plus focused current continuation; `docs/logs/final-complete-functional-check.log`, `docs/logs/bonus-a-guest-tests.log` |
| IPC / Console | CRLF, ring wrap, full and long input recovery; `ppoll` timeout/readiness/errors; ioctl errors and winsize | `ipctest`; `docs/tools/ipc_qtests.py` | PASS on exact commit `3b869f1`: `docs/logs/head-3b869f1-final-20261224T053456Z/ipc-guest.log` |
| Poll: `poll-pipe-ready`, `poll-pipe-hup` | empty/readable readiness and writer-closed HUP | `finaltests poll` | PASS: exact extended guest log |
| Tools: `tools-commands` | stats/process commands and real filesystem utility aliases, including non-mutating `pwd` from a nested cwd | `finaltests tools`; focused shell `pwd` QEMU check | PASS on exact continuation: `logs/final-complete-functional-check.log` and `logs/final-complete-targeted-guest.log` |
| Pressure: `pressure-resources-1000` | 1000 create/write/read/close/unlink and pipe lifecycles | `finaltests pressure`; release profile | NOT RUN by user request; the short family is disabled and no pressure pass is claimed |
| Fault injection: `vm_split_oom_atomicity`; `oom-pipe2-rollback`, `oom-fork-rollback`, `oom-exec-preserves-process`, `oom-cache-object-reclaim`, `oom-shared-page-cleanup` | Fail the second VMA split-node allocation; fail object/page allocation at pipe2, fork, Exec and shared-file fault sites; verify errno, surviving mappings/process state, FD counts, cache reclaim and retry | `mmaptest` and test-only `oomtest`; build with `OS_LAB_FAULT_INJECTION=ON`, run with `QTEST_FAULT_INJECTION=1` | PASS on exact commit `3b869f1`, CPUs 1/2/4: `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu{1,2,4}-guest.log` |
| Crash recovery: `G06_CRASH_CUT` ordinals 1–10 | Kill QEMU after each completed WAL data/header/home write on an independent raw image; reboot the same image; require a whole OLD/NEW 2 KiB file, a durable post-recovery write, and a third-boot check | Test-only `crashtest`, cache checkpoint hook and `g06_crash_qemu.py`; course block-device model, no hardware power-loss claim | PASS on exact commit `3b869f1`: 10 valid cuts and third-boot checks in `docs/logs/g06-3b869f1-20261224T051008Z/cuts/`; cut 11 correctly reports no further checkpoint write. Rename/create/truncate/link/unlink crash matrix remains open |
| Image capacity: official and extended | root directory, direct/indirect data blocks, inode count and per-file maximum; preserve 1000-block official image and fit 4096-block extension image | `mkfs` preflight; `image_capacity_test.py`; release image logs | Host scenarios PASS; exact official and extended release images built and booted |
| Harness negative tests | echo-only, missing marker, guest failure, panic, unexpected QEMU error, timeout, abnormal host exit; guest/host/registry ID equality | `docs/tools/qtest_harness_selftest.py` | PASS on exact commit `bc87998`: `docs/logs/head-bc87998-20261223T185906Z/harness-selftest.log` |

[上游快照与保留策略](FINAL-TEST-PRESERVATION.md) · [当前扩展及边界](FINAL-BONUS.md)
