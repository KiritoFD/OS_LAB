# LabFinal Cross-Module Interfaces and Lock Order

This is the integration contract for G00–G11. It records the contract before parallel implementation; every agent handoff must update it when a signature or ownership rule changes.

## VM/user-memory contract

- `vm_prepare_user_range`/equivalent validates the full overflow-safe range, faults in legal lazy pages, resolves COW for writes, and returns an error without creating pages for illegal addresses.
- `copyin` and ordinary `copyout` use validated user mappings. Exec-only construction uses a separate build path with an explicitly legal new address space.
- No user page allocation, disk I/O, or blocking wait occurs while a pipe/cache/shared-page spinlock is held.

## Lock-order contract (source paths reviewed; cross-owner exceptions below)

1. User-buffer range validation/fault-in finishes before endpoint, OFD, target-inode, cache or pipe operation locks. File-backed fault-in may take only its VMA backing inode lock during the fault, with no operation lock held, and releases it before returning.
2. An OFD serialization lock, when needed for shared offset/flags, may precede transaction begin; it must not be acquired while holding an inode or cache lock.
3. A filesystem mutation obtains its log transaction/reservation before the inode data lock. In the BA1 main workspace, both file writes and shared-map writeback follow begin-op → inode data lock → unlock → end-op.
4. Inode sleep lock → block-cache sleep lock is allowed for a single data path. Cache metadata spinlock is only held for metadata/refcount operations and is released before waiting for a block lock or performing device I/O.
5. Shared-page registry spinlock must never nest page allocation, inode lock, transaction wait, or device I/O. Look up/publish in short critical sections and do slow work outside.
6. Pipe/console predicate lock → semaphore lock → scheduler lock is the wake path. Waiters release endpoint/console lock before semaphore sleep, then recheck the condition; scheduler lock never nests filesystem I/O or endpoint locks.

Agents must verify every acquisition path and document exceptions before merging. The goal is not to assert a total order that the current source violates.

### A1 VM path audit

- `read`/`write` syscall wrappers preflight complete user ranges before `file_read`/`file_write`; file-backed user buffers may fault under their VMA backing inode lock only before entering the target OFD operation. Locked file/pipe/console paths use resident-only prepared copies.
- Shared-file fault-in releases registry lock before page allocation and inode I/O, then reacquires it only to publish. Shared unmap writes back under begin-op → inode → cache, releases inode and transaction, then drops the shared alias.
- The original A1 audit flagged ordinary writes holding the inode lock across begin-op. The BA1 main-workspace path below resolves that inversion. File coherence callbacks and fault publication take the registry spinlock **inside** the inode data lock; neither waits for an inode while holding the registry lock.
- A1 owner tests compile/link with `-Werror` only; no VM QEMU/runtime claim is made. Full ownership/evidence handoff is in `FINAL-WORKLOG.md`.

### A1/A2 trap and Exec merge contract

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
- `openat` reserves a global file object and process fd slot before beginning a path mutation. The reserved object remains `FD_NONE` until validation succeeds; every later failure clears the fd slot and returns the file object to the freelist before returning. Thus `EMFILE`/`ENFILE` cannot follow an `O_TRUNC` or leave an `O_CREAT` directory entry behind.

### BA1 — positioned I/O (main workspace)

- AArch64 `pread64` (67) and `pwrite64` (68) receive `(fd, buffer, count, signed_offset)` in `x0..x3`. Buffer preflight precedes file locks. Only regular files accept positioned I/O; POSIX `pwrite` honors its offset even with `O_APPEND`.
- The in-memory inode's `io_lock` serializes `read`, `write`, `pread`, `pwrite`, `getdents64` and `lseek` across chunks. Only sequential transfers advance `File.off`. The shorter data lock protects size, block mappings and the shared-page handoff. Log completion never takes `io_lock`. Device I/O runs after releasing both locks.
- `BlockCache.try_alloc` reports exhaustion with `(usize)-1`; the Lab5 `alloc` interface keeps its original panic contract. `inodes.write` returns the committed prefix length for the caller's transaction. A failed first indirect allocation releases an unused index in that same transaction.

### BA2 — file resize

- AArch64 `ftruncate` (46) and `truncate` (45) accept a signed `long` length. Negative values return `EINVAL`; non-regular descriptors return `EINVAL`, read-only regular fds return `EBADF`, and lengths above `INODE_MAX_BYTES` return `EFBIG`.
- Both paths serialize with the inode's `io_lock` before reserving a transaction, then use `inode_resize()` while holding the inode data lock. Shrink removes direct/indirect data blocks and empty indirect indexes in the same transaction; a retained partial block is zeroed past EOF. Growth publishes a sparse zero range and clears any existing EOF tail before changing `num_bytes`.
- A successful resize clears live shared-file aliases through `shared_page_write()` while `io_lock` is held. The path variant records `old_size` before resizing so growth and shrink use the same coherence rule as the fd variant. Directory cleanup may call the same block-reclaim primitive only for complete empty trailing blocks, preserving the 16-byte directory-slot ABI.

### BA8 — synchronous open flags

- `openat` accepts and stores `O_SYNC` and `O_DSYNC` in shared `File.flags`; `F_GETFL` observes them through duplicated descriptors. `F_SETFL` only changes `O_APPEND`/`O_NONBLOCK` and preserves synchronization bits.
- Regular-file writes already wait for each bounded log transaction to checkpoint before returning. Under the course block-device contract this is the synchronous behavior for both flags, with no redundant second sync. The device driver does not negotiate `VIRTIO_BLK_F_FLUSH`, so this does not claim host write-cache flush semantics.

### BA4 — current working directory

- AArch64 `getcwd` (17) walks the current directory's on-disk `..` entry to a parent inode, then searches that parent for the child inode number to recover each component name. It returns an absolute NUL-terminated path including the NUL byte count; `/` is the root representation.
- The path is measured before output. A short buffer returns `ERANGE`, a zero-sized buffer returns `EINVAL`, and a failed user copyout preflight returns `EFAULT`. If an unlinked cwd no longer has a parent directory entry, the call returns `ENOENT`. The lookup uses bounded inode references and never holds two directory locks at once.

### BA3 — file synchronization (main workspace)

- AArch64 `fsync` (82) and `fdatasync` (83) take a regular fd, including a read-only alias. They preserve `File.off`. Bad descriptors return `EBADF`; pipe, device and directory descriptors return `EINVAL`. The course log checkpoints data with its block mappings and inode, so both calls provide the same guarantee.
- `sync_fd` takes `ip->io_lock` across `shared_pages_sync`. All shared-file unmaps take the same lock through `shared_page_drop`, keeping each selected frame alive while the registry spinlock is released. A new alias acquires both its mapping and physical frame references under the registry lock; `user_page_dup` only takes the frame counter lock and never allocates. A fault does not wait for `io_lock`.
- Writeback order is `io_lock → begin_op → inode data lock → cached block(s) → unlock inode → end_op`. Each transaction compares at most four aligned blocks below EOF with raw `inodes.read`. Equal blocks, including holes, need no log record. Extending a file through a gap clears any resident EOF padding there before publishing the write.
- A failed explicit sync leaves the mapping available for retry. Unmap records its error on the in-memory inode; the next otherwise successful sync reports it once. A failed VirtIO request latches a device-wide `EIO` until reboot, preventing later journal writes from publishing incomplete redo data or clearing a needed header. The driver does not negotiate `VIRTIO_BLK_F_FLUSH`; the guarantee ends at completed block writes in the course device model.

### BA5 — hard links

- AArch64 `linkat` (37) accepts only `flags == 0`; absolute paths ignore their
  dirfd and relative paths require an open directory fd. The source must be a
  live non-directory inode, and the target must be a new name in an existing
  directory. Directory sources, invalid dirfds, duplicate names, unsupported
  flags, overlong components and link-count exhaustion return errors without a
  directory or link-count mutation.
- The source inode reference and target parent are retained through one log
  transaction. The parent directory entry and source `num_links` are published
  in the same transaction, so aliases share inode data and an unlink of one
  name does not reclaim the inode while another name or open reference remains.

### BA6 — atomic rename

- AArch64 `renameat` (38) is owned by `kernel/sysrename.c` and accepts old/new dirfds and paths. Relative paths require a directory base; absolute paths ignore the corresponding dirfd. Empty, overlong, `.` and `..` final components are rejected before mutation.
- A sleepable global rename lock serializes ancestry changes. Parent directory inodes are locked in ascending inode-number order; source/target inodes are then locked in ascending inode-number order. The syscall obtains its log transaction before inode locks. The fixed current operation budget is sufficient for both directory entries, parent/link metadata, `..`, target reclamation metadata and the bitmap.
- All source existence, target type/nonempty, parent-live, same-inode and descendant-cycle checks complete before the first write. A missing target is installed before source removal within the same redo transaction; same-directory missing-target renames rewrite the source slot in place so a full directory does not need an extra slot. Replacement writes the source inode into the target slot, then removes the source slot and drops the replaced target's link. Directory moves update `..` and parent child-directory counts in the same transaction. The current filesystem has a fixed `OP_MAX_NUM_BLOCKS` reservation; rename crash-cut and worst-case distinct-block accounting remain required evidence before this interface is considered closed.
- CWD stores an inode reference rather than a cached string. Since `getcwd` reconstructs names from `..` and parent entries on every call, renaming a live cwd updates its displayed path without a separate string update. Moving a directory below itself returns `EINVAL` and a nonempty directory target returns `ENOTEMPTY`.

### BA7 — filesystem space (main workspace)

- AArch64 `statfs` (43) resolves an existing pathname. `fstatfs` (44) accepts any inode-backed fd, including an unlinked file or device node, and leaves its offset unchanged. A pipe has no mounted filesystem here (`EINVAL`); invalid descriptors return `EBADF`. Both preflight the entire musl `struct statfs` output, including COW, before taking filesystem locks.
- `init_space_accounting()` runs after redo replay and before the first transaction. Each inode-table/bitmap block contributes one `u16` count. Only data blocks and slots `1..num_inodes-1` are usable. `INODE_INVALID` frees a slot; a zero link count alone does not. Allocation hints, directory names and logical file lengths are not accounting inputs.
- `cache_checkpoint` counts immutable home images outside the cache spinlock, then publishes all counts under that lock before waking waiters. `cache_free_space()` sums the two ranges under the same lock without disk I/O. The syscall copies the snapshot out after releasing the lock. An unavailable count table returns `ENOMEM`; the device failure latch makes the syscall return `EIO` until remount.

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
