# LabFinal Cross-Module Interfaces and Lock Order

This is the integration contract for G00–G11. It records the contract before parallel implementation; every agent handoff must update it when a signature or ownership rule changes.

## VM/user-memory contract

- `vm_prepare_user_range`/equivalent validates the full overflow-safe range, faults in legal lazy pages, resolves COW for writes, and returns an error without creating pages for illegal addresses.
- `copyin` and ordinary `copyout` use validated user mappings. Exec-only construction uses a separate build path with an explicitly legal new address space.
- No user page allocation, disk I/O, or blocking wait occurs while a pipe/cache/shared-page spinlock is held.

## Provisional lock-order contract (owners must validate against call graphs)

1. User buffer range fault-in/pinning occurs before endpoint, OFD, inode, cache or pipe spinlocks.
2. An OFD serialization lock, when needed for shared offset/flags, may precede transaction begin; it must not be acquired while holding an inode or cache lock.
3. A filesystem mutation obtains its log transaction/reservation before the inode sleep lock. This closes the currently audited inversion: shared-map unmap uses begin-op → inode, while ordinary file write currently uses inode → begin-op.
4. Inode sleep lock → block-cache sleep lock is allowed for a single data path. Cache metadata spinlock is only held for metadata/refcount operations and is released before waiting for a block lock or performing device I/O.
5. Shared-page registry spinlock must never nest page allocation, inode lock, transaction wait, or device I/O. Look up/publish in short critical sections and do slow work outside.
6. Pipe/console predicate lock → semaphore lock → scheduler lock is the wake path. Waiters release endpoint/console lock before semaphore sleep, then recheck the condition; scheduler lock never nests filesystem I/O or endpoint locks.

Agents must verify every acquisition path and document exceptions before merging. The goal is not to assert a total order that the current source violates.

## Process/Exec contract

- `wait4(pid, status, options, rusage)` is the AArch64 ABI. Supported PID/options and unsupported signal/process-group semantics are explicit.
- VM clone/teardown ownership transfers only after all child references/PTEs are installed; failure rolls back every acquired reference.
- Exec validates and constructs a new address space before closing CLOEXEC descriptors or destroying the old one.

## File/FD contract

- Per-process fd flags are separate from shared open-file status flags. `dup`/`fork` share OFD offset/status; independent `open` does not.
- Any `begin_op/end_op` pair may sleep; it must not be nested under a spinlock or a lock whose order can be inverted by I/O completion.
- Inode locks precede inode data access; transaction reservation is obtained before locks that may block other transactions. Shared mapping writeback uses a non-recursive inode hook.

### A3 validation (2026-12-23)

- `file_write()`/`pwrite()` use OFD sleep lock → per-inode write-serialization sleep lock → `begin_op()` → inode sleep lock → block-cache sleep lock. The inode data lock is released before `end_op()`; `end_op()` can checkpoint/wait while OFD/write-serialization locks remain held because neither log commit nor shared-page writeback acquires them.
- Shared-map unmap remains `begin_op()` → inode sleep lock → block-cache sleep lock. A writer never waits for `begin_op()` while holding the inode lock, so the audited inode→transaction / transaction→inode cycle is removed. The per-inode write serializer is not acquired by unmap.
- `begin_op()` currently takes the cache metadata spinlock and adds a transaction context; it does not sleep or reserve a global block budget. `cache_sync()` snapshots at most `OP_MAX_NUM_BLOCKS` distinct blocks per context. `end_op()` releases the cache spinlock before device writes and before sleeping on the completion semaphore. This implementation fact is important: do not describe `begin_op()` as a sleeping log-space reservation.
- The cache path is metadata spinlock (short, released) → block sleep lock → device I/O for acquire; transaction checkpoint drops the metadata spinlock before device I/O. `file_close()` drops the file-table spinlock before `begin_op()`/inode put. Namespace mutations serialize with `fs_namespace_lock` → `begin_op()` → inode locks; the transaction engine never takes the namespace lock.
- Evidence: `file_io_test:test_write_truncate_lock_order` runs two positional writers plus repeated truncate-to-zero/grow transactions on one inode; all threads join. Current host log: `docs/logs/a3-file-io.log`. Official cache 23/23 and inode 8/8 logs are `docs/logs/a3-cache.log` and `docs/logs/a3-inode.log`; QEMU guest log is `docs/logs/a3-qemu.log`. A source-level lock-order table and evidence limitations are in `docs/A3-FSFD-IMPLEMENTATION.md`.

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
- `os_proc_info` returns one bounded snapshot by PID, not a raw kernel pointer. It copies scalar PID/PPID/state data while holding scheduler protection, releases that lock, then copies to user memory. Missing PID returns `-ESRCH`.
- Stats/proc snapshot APIs must not return pointers into kernel tables or leave output partially initialized on a version/size error.
