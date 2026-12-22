# LabFinal Cross-Module Interfaces and Lock Order

This is the integration contract for G00–G11. It records the contract before parallel implementation; every agent handoff must update it when a signature or ownership rule changes.

## VM/user-memory contract

- `vm_prepare_user_range`/equivalent validates the full overflow-safe range, faults in legal lazy pages, resolves COW for writes, and returns an error without creating pages for illegal addresses.
- `copyin` and ordinary `copyout` use validated user mappings. Exec-only construction uses a separate build path with an explicitly legal new address space.
- No user page allocation, disk I/O, or blocking wait occurs while a pipe/cache/shared-page spinlock is held.

## Lock-order contract (source paths reviewed; cross-owner exceptions below)

1. User-buffer range validation/fault-in finishes before endpoint, OFD, target-inode, cache or pipe operation locks. File-backed fault-in may take only its VMA backing inode lock during the fault, with no operation lock held, and releases it before returning.
2. An OFD serialization lock, when needed for shared offset/flags, may precede transaction begin; it must not be acquired while holding an inode or cache lock.
3. A filesystem mutation obtains its log transaction/reservation before the inode sleep lock. This closes the currently audited inversion: shared-map unmap uses begin-op → inode, while ordinary file write currently uses inode → begin-op.
4. Inode sleep lock → block-cache sleep lock is allowed for a single data path. Cache metadata spinlock is only held for metadata/refcount operations and is released before waiting for a block lock or performing device I/O.
5. Shared-page registry spinlock must never nest page allocation, inode lock, transaction wait, or device I/O. Look up/publish in short critical sections and do slow work outside.
6. Pipe/console predicate lock → semaphore lock → scheduler lock is the wake path. Waiters release endpoint/console lock before semaphore sleep, then recheck the condition; scheduler lock never nests filesystem I/O or endpoint locks.

Agents must verify every acquisition path and document exceptions before merging. The goal is not to assert a total order that the current source violates.

### A1 VM path audit

- `read`/`write` syscall wrappers call `user_writeable`/`user_readable` before `file_read`/`file_write`; the implementation validates the complete VMA range first, then faults pages in. A file-backed user buffer can take its *backing* inode lock during that fault-in, but no target-file/OFD/pipe/cache operation lock is held yet, and the backing inode lock is released before the wrapper enters the target operation.
- User page faults and VM COW resolve take/release allocator `page_lock` without holding the shared-page registry or inode lock. Shared-file fault-in performs registry lookup, releases `shared_page_lock`, allocates and reads under the inode sleep lock, releases the inode lock, then reacquires the registry lock to publish.
- Normal I/O preflight is explicit: `read`/each `readv` iovec calls `user_writeable` before `file_read`; `write`/each `writev` iovec calls `user_readable` before `file_write`; `pipe2` prepares both output descriptors before allocation; pipe reads/writes run only after their syscall buffer preflight. `fstat`, `newfstatat`, `clock_gettime`, `gettimeofday`, `ppoll`, and `wait4` prepare output ranges before entering file/log/pipe/scheduler operations. `ioctl` currently takes no output pointer. `user_strlen` preflights/faults every byte before direct reads.
- Locked data paths use `copyin_prepared`/`copyout_prepared`, which only check resident PTE/VMA permissions and never fault pages in. This covers `file_read`/`file_write` under inode locks and pipe/console reads under predicate locks. Exec uses `copyout_build` only after registering an `ST_BUILD` writable stack VMA; that entry checks the full range is within build-authorized VMAs before lazy allocation.
- Shared unmap/writeback follows `begin_op` → inode sleep lock → cache access, then releases the inode lock and transaction before taking `shared_page_lock` to drop the alias.
- **Current cross-owner exception:** `file_read` and `file_write` call `shared_page_read`/`shared_page_write` while holding the inode sleep lock; those helpers take `shared_page_lock`. The call paths are inode → registry only (registry lookup/publish/drop never holds the registry lock while taking an inode lock), so no reverse edge is present, but this violates the no-nesting rule. A3 should move the coherence callbacks outside the inode critical section while preserving file-I/O linearization. The existing regular `file_write` path also holds the inode lock across `begin_op`, the D21 transaction/inode inversion identified above; A3 owns that fix.
- VM shared-file writeback and shared-anonymous fault/teardown allocate or perform I/O only outside their registry/object spinlocks. This audit is source-path validated; concurrency stress remains pending.

VM behavior additions: ordinary `copyout` accepts only a complete writable VMA (plus no special write access to bootstrap page 0); `copyout_build` requires the Exec-only `ST_BUILD` capability. `mprotect(PROT_NONE)` revokes the leaf PTE's EL0 user bit while preserving the private frame for a later permission restore. AArch64's expressible user data permissions treat `PROT_WRITE`/`PROT_EXEC` as implying read. `msync(MS_ASYNC)` currently performs the same synchronous writeback as `MS_SYNC`; unsupported flag combinations fail. `MADV_DONTNEED` discards private pages, syncs/drops shared-file aliases, and drops only this pgdir's shared-anonymous PTE reference so access refaults the retained backing page.

Physical stats `page_total` counts allocator-managed pages from aligned kernel end through `PHYSTOP`; `page_free` is the locked sum of never-issued bump pages and reclaimed free-list pages. Legacy `pstat`/`left_page_cnt()` remains a bump-only historical value, not a physical-free snapshot. Empty lower-level page-table branches are pruned after clearing parent entries and performing the architectural TLB invalidation/barrier; the per-pgdir L0 root remains until teardown. A final partial file-backed page exposes file bytes and zero-fills the remainder; a complete page beginning at/after EOF faults.

### A1/A2 trap merge requirement

`paging.h` exposes `pgfault_handler(u64 iss, bool instruction)`. The unified `trap_global_handler` must pass `ec == ESR_EC_IABORT_EL0` as its second argument and retain A2's atomic kill semantics. Specifically, keep A2's `__atomic_store_n(&thisproc()->killed, true, __ATOMIC_RELEASE)` and delayed `proc_is_killed(this)`/`exit_signal(this->term_signal != 0 ? this->term_signal : 9)` path while applying the page-fault call hunk. The A1 source call compiles in the owned native object build; runtime remains unverified.

## Process/Exec contract

- `wait4(pid, status, options, rusage)` is the AArch64 ABI. Supported PID/options and unsupported signal/process-group semantics are explicit.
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

## Bonus C ABI allocation (frozen by main agent)

- Use the standard AArch64 syscall numbers already exposed by musl for `getppid` (173), `kill` (129), and `nanosleep` (101); do not redefine their numbers. `kill(pid, sig)` supports only signal 0, SIGTERM and SIGKILL; unsupported signals return `-EINVAL`.
- Reserve custom syscall 501 as `os_stats(version, out, out_size)` and 502 as `os_proc_info(pid, out)`. Keep existing `pstat=500` unchanged. Unsupported version/undersized output returns an error; syscall output always validates/faults in user memory before use.
- Shared `common/os_stats.h` now defines the version-1 fixed-width stats and process-info structures, documented units, and `vm_stats_fill`, `proc_stats_fill`, `fs_stats_fill`, and `ipc_stats_fill` contribution hooks. Owners only modify their own fields; main-agent review is required before changing field layout.
- Field ownership: A1 fills physical page total/free and VM fault/VMA/shared-page counters; A2 fills process gauges/fork-exit/context-switch counters; A3 fills FD/inode/block/cache/log counters; A4 fills pipe/console/UART counters and coordinated VirtIO request counters.
- `os_proc_info` returns one bounded snapshot by PID, not a raw kernel pointer. It copies scalar PID/PPID/state data while holding scheduler protection, releases that lock, then copies to user memory. Missing PID returns `-ESRCH`.
- Stats/proc snapshot APIs must not return pointers into kernel tables or leave output partially initialized on a version/size error.
