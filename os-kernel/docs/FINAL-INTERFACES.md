# LabFinal Cross-Module Interfaces and Lock Order

This is the integration contract for G00–G11. It records the contract before parallel implementation; every agent handoff must update it when a signature or ownership rule changes.

## VM/user-memory contract

- `vm_prepare_user_range`/equivalent validates the full overflow-safe range, faults in legal lazy pages, resolves COW for writes, and returns an error without creating pages for illegal addresses.
- `copyin` and ordinary `copyout` use validated user mappings. Exec-only construction uses a separate build path with an explicitly legal new address space.
- No user page allocation, disk I/O, or blocking wait occurs while a pipe/cache/shared-page spinlock is held.

## Lock-order contract and A4 validation

1. User buffer range fault-in/pinning occurs before endpoint, OFD, inode, cache or pipe spinlocks.
2. An OFD serialization lock, when needed for shared offset/flags, may precede transaction begin; it must not be acquired while holding an inode or cache lock.
3. A filesystem mutation obtains its log transaction/reservation before the inode sleep lock. This closes the currently audited inversion: shared-map unmap uses begin-op → inode, while ordinary file write currently uses inode → begin-op.
4. Inode sleep lock → block-cache sleep lock is allowed for a single data path. Cache metadata spinlock is only held for metadata/refcount operations and is released before waiting for a block lock or performing device I/O.
5. Shared-page registry spinlock must never nest page allocation, inode lock, transaction wait, or device I/O. Look up/publish in short critical sections and do slow work outside.
6. Pipe predicate lock → pipe semaphore lock → scheduler lock is the wake path. Pipe waiters release the endpoint lock before semaphore sleep, then reacquire it and recheck the condition.
7. Process console writes use an output serialization lock. UART IRQ/poll input only takes the console predicate lock and never waits for a lock that may be held by an interrupted CPU-0 writer. Console readers fault-in output buffers before acquiring the predicate lock and release it before semaphore sleep.
8. Poll readiness snapshots take a pipe predicate lock only while reading endpoint/ring state; it is released before sleeping on the poll event semaphore. Endpoint changes wake poll waiters while the predicate remains protected.

The A4 call-graph review and test plan are recorded in `docs/IPC-TESTS.md`. No pipe endpoint lock is held across user copy, page preparation, or blocking wait. Console's in-lock `copyout` is preceded by `user_writeable` fault-in/COW resolution for that byte, so it cannot allocate a user page while locked.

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
- Shared `common/os_stats.h` defines the version-1 fixed-width stats and process-info structures, documented units, and `vm_stats_fill`, `proc_stats_fill`, `fs_stats_fill`, `ipc_stats_fill`, and `virtio_stats_fill` hooks. Owners only modify their own fields; main-agent review is required before changing field layout.
- A4 provides `ipc_stats_fill` for pipe plus console/UART counters and `virtio_stats_fill` for device requests. The stats dispatcher must call both hooks; they read atomic counters and do not synthesize request values from cache operations.
- `os_proc_info` returns one bounded snapshot by PID, not a raw kernel pointer. It copies scalar PID/PPID/state data while holding scheduler protection, releases that lock, then copies to user memory. Missing PID returns `-ESRCH`.
- Stats/proc snapshot APIs must not return pointers into kernel tables or leave output partially initialized on a version/size error.
