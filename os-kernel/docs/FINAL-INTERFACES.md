# LabFinal Cross-Module Interfaces and Lock Order

> 2026-12-26 · 当前开发与交付分支为 `main`。[交付计划](FINAL-PLAN.md)和[验证记录](FINAL-VALIDATION.md)列出本轮实现与实测范围。以下阶段记录保留当时的提交、路径与测试口径。

## 当前约束

每个 syscall 处理函数使用外部链接，重名在链接阶段报错。目录写操作先获取统一命名空间锁，再开始事务，最后释放目录锁和引用、结束事务、释放命名空间锁。信号量等待节点属于当前进程，只有入队进程恢复并持锁脱队后才可复用。VirtIO 复用 Buf 前必须消费对应的 IRQ 完成信号。

This is the integration contract for G00–G11. It records the contract before parallel implementation; every agent handoff must update it when a signature or ownership rule changes.

## VM/user-memory contract

- `vm_prepare_user_range`/equivalent validates the full overflow-safe range, faults in legal lazy pages, resolves COW for writes, and returns an error without creating pages for illegal addresses.
- `copyin` and ordinary `copyout` use validated user mappings. Exec-only construction uses a separate build path with an explicitly legal new address space.
- No user page allocation, disk I/O, or blocking wait occurs while a pipe/cache/shared-page spinlock is held.

## Lock-order contract and A4 validation

1. User-buffer range validation/fault-in finishes before endpoint, OFD, target-inode, cache or pipe operation locks. File-backed fault-in may take only its VMA backing inode lock during the fault, with no operation lock held, and releases it before returning.
2. An OFD serialization lock, when needed for shared offset/flags, may precede transaction begin; it must not be acquired while holding an inode or cache lock.
3. Ordinary file writes and truncate obtain `begin_op` before the inode data lock and release the inode lock before checkpoint. Shared-page writeback follows writer serializer → `begin_op` → inode → cache; it never waits for `begin_op` while holding the inode.
4. Inode sleep lock → block-cache sleep lock is allowed for a single data path. Cache metadata spinlock is only held for metadata/refcount operations and is released before waiting for a block lock or performing device I/O.
5. Shared-page registry spinlock must never nest page allocation, inode lock, transaction wait, or device I/O. Look up/publish in short critical sections and do slow work outside. The inode writer serializer protects shared-page lookup/publication, dirty transitions, alias retirement and frame sync. Writable aliases are write-protected and TLB-invalidated before descriptor coherence updates or durable writeback; frames are released only after invalidation completes.
6. Pipe predicate lock → pipe semaphore lock → scheduler lock is the wake path. Pipe waiters release the endpoint lock before semaphore sleep, then reacquire it and recheck the condition.
7. Console process output uses an output serialization lock. UART IRQ/poll input takes only the console predicate lock and never waits for a lock held by an interrupted CPU-0 writer. Console readers fault-in output buffers before taking the predicate lock and release it before semaphore sleep.
8. Poll readiness snapshots take a pipe predicate lock only while reading endpoint/ring state; it is released before sleeping on the poll event semaphore. Endpoint changes wake poll waiters while the predicate is protected.
9. Pipe and Console waits atomically join the event semaphore before releasing the predicate lock, then reacquire the predicate lock after wake and recheck the condition. This closes the check-to-sleep lost-wakeup window.

The A4 call-graph review and test plan are in `docs/IPC-TESTS.md`. No pipe endpoint lock is held across user-buffer copy, page preparation, or blocking wait. Console's in-lock `copyout_prepared` is preceded by `user_writeable` fault-in/COW resolution for that byte, so it cannot allocate a user page while locked. Agents must document source-validated exceptions; the contract is not a claim that the current implementation already has no exceptions.

### A1 VM path audit

- `read`/`write` syscall wrappers preflight complete user ranges before `file_read`/`file_write`; file-backed user buffers may fault under their VMA backing inode lock only before entering the target OFD operation. Locked file/pipe/console paths use resident-only prepared copies.
- Shared-file fault-in holds the per-inode writer serializer across cache lookup/page load, alias registration and PTE publication. Shared unmap/sync uses the same serializer and revokes writable aliases before writeback or release.
- Descriptor write and shared-map writeback both reserve the transaction before taking the inode data lock; `end_op` runs after dropping the data lock. The writer serializer is not acquired by cache completion.
- A1 owner tests compile/link with `-Werror` only; no VM QEMU/runtime claim is made. Full ownership/evidence handoff is in `FINAL-WORKLOG.md`.
- A1 VM API is `pgfault_handler(u64 iss, bool instruction)`; trap dispatch passes `ec == ESR_EC_IABORT_EL0` while preserving A2's atomic killed-state store and signal-aware delayed user exit.
- Exec sets and clears `ST_BUILD` only while constructing its new stack; ordinary user `copyout` never uses that build privilege. Exec VMA records set `prot/max_prot` consistently with ELF flags and stack/guard policy.

## Process/Exec contract

- `wait4(pid, status, options, rusage)` is the AArch64 ABI. Supported PID/options and unsupported signal/process-group semantics are explicit.
- Kernel code must not include musl `<sys/wait.h>` directly because its `<signal.h>` declares the user `kill(pid_t,int)` and conflicts with the kernel process helper; use kernel-local wait option constants or a freestanding ABI header.
- VM clone/teardown ownership transfers only after all child references/PTEs are installed; failure rolls back every acquired reference.
- Exec validates and constructs a new address space before closing CLOEXEC descriptors or destroying the old one.

## File/FD contract

- Per-process fd flags are separate from shared open-file status flags. `dup`/`fork` share OFD offset/status; independent `open` does not.
- Any `begin_op/end_op` pair may sleep; it must not be nested under a spinlock or a lock whose order can be inverted by I/O completion.
- Inode locks precede inode data access; transaction reservation is obtained before locks that may block other transactions. Shared mapping writeback uses a non-recursive inode hook.

## IPC/Console contract

- Pipe ownership is held by open file object references; last endpoint close changes readiness and wakes waiters before object reclamation.
- `n <= PIPE_BUF` writes are copied outside the pipe lock, then committed atomically under the lock or return EAGAIN without partial data in nonblocking mode.
- Console EOF is an event, not permanent global process state. CRLF is one logical line terminator.
- Poll returns one readiness count per descriptor, honors requested events, and reports ERR/HUP/NVAL independently.

## Final integration rule

Any change to `sysfile.c`, `proc.h`, `paging.h`, `file.h`, `sem.h`, `syscallno.h`, `core.c`, or build/image registration requires main-agent review and a full affected-module rebuild. Agents must not silently duplicate syscall definitions or alter the official disk ABI.

## Official and extension image contract

- `OS_LAB_EXTENDED_IMAGE=OFF` is the default and preserves the official user
  binary list and 1000-block filesystem. The verification-only `finaltests`
  binary is not installed into this image.
- `OS_LAB_EXTENDED_IMAGE=ON` is an opt-in verification image: it adds
  `finaltests`, `ipctest`, and multicall `tools`, sets mkfs capacity to 4096 blocks, and keeps the same on-disk
  layout. `mkfs` preflights each input size, direct/indirect data blocks, root
  directory blocks and inode count. The 1000-block threshold is unchanged.
- A5's full/stress/release QEMU driver uses
  `build/final-extended/boot/sd.img` and sets `OS_BUILD` to that same build
  directory. `scripts/verify.sh` stays on the default image and runs the
  official `usertests`/`mmaptest` with `QTEST_EXTENSIONS=0`; A5 families run
  against the extended image. A4/main should preserve this conditional when
  registering guest tools or changing the shell image list. `OS_EXTENDED_IMAGE=ON` is a compatibility alias for the same extended profile.

## Bonus B mapping and statistics contract

- AArch64 `msync` accepts exactly `MS_SYNC` or `MS_ASYNC`; the current
  implementation performs synchronous writeback for either flag. It validates
  page-aligned ranges fully covered by VMAs and synchronizes resident shared-file
  aliases in the requested address range. Anonymous/private mappings have no
  persistent backing and require no writeback. Failed writeback returns its
  error and leaves retryable dirty state. Each inode page writeback transaction
  is bounded to four 512-byte data blocks; a dedicated worst-case distinct-block
  budget proof/test remains open.
- `os_stats_v1` remains the 280-byte version-1 ABI. `os_stats_v2` is 288 bytes,
  preserves the entire v1 structure as its prefix, and appends
  `physical_page_allocations`. The counter is a cumulative number of successful
  physical-frame allocations since boot, including recycled frames and slab
  backing pages. A V2 snapshot carries version 2 and the V2 size in the prefix.
- The `mmaptest` VM experiment reserves 64 MiB (16,384 pages) lazily, samples
  V2 stats before/after a small number of touches and after fork/COW, then
  unmaps the range and verifies free-page recovery. Current exact candidate
  result is 0 allocations untouched, 4 for sparse touches, and 13 over the
  fork/COW workload; this is an experiment result, not a general upper bound.
- The dedicated `MSYNC_REBOOT` host test uses a private raw image. The first
  guest writes a shared mapping and returns from `msync(MS_SYNC)`, then blocks;
  the host kills QEMU before `munmap`/process exit. A second QEMU boot reads and
  verifies the bytes, then removes the fixture. This proves persistence under
  the course redo-log/block-device model, not hardware cache flush semantics.

## Bonus C ABI allocation (frozen by main agent)

- Use the standard AArch64 syscall numbers already exposed by musl for `getppid` (173), `kill` (129), and `nanosleep` (101); do not redefine their numbers. `kill(pid, sig)` supports only signal 0, SIGTERM and SIGKILL; unsupported signals return `-EINVAL`.
- Reserve custom syscall 501 as `os_stats(version, out, out_size)` and 502 as `os_proc_info(pid, out)`. Keep existing `pstat=500` unchanged. Unsupported version/undersized output returns an error; syscall output always validates/faults in user memory before use.
- Shared `common/os_stats.h` keeps the 280-byte version-1 fixed-width snapshot and adds a compatible 288-byte version-2 snapshot with the complete v1 structure as its prefix. V2 appends `physical_page_allocations`, the cumulative count of successful physical-frame allocations since boot, including reused frames and slab backing pages but excluding failed requests. The 32-byte process-info structure remains separately versioned.
- Field ownership: A1 fills physical page total/free, V2 physical allocations, and VM fault/VMA/shared-page counters; A2 fills process gauges/fork-exit/context-switch counters; A3 fills FD/inode/block/cache/log counters; A4 fills pipe/console/UART counters and coordinated VirtIO request counters.
- `os_proc_info` returns one bounded snapshot by PID, not a raw kernel pointer. It copies scalar PID/PPID/state data while holding scheduler protection, releases that lock, then copies to user memory. Missing PID returns `-ESRCH`.
- Stats/proc snapshot APIs must not return pointers into kernel tables or leave output partially initialized on a version/size error.
