# IPC, terminal, shell, and tool validation

## Lock sequence reviewed

- Pipe writer: allocate scratch page and copy the complete `n <= PIPE_BUF`
  record with `copyin_prepared` before taking `Pipe.lock`; under that lock, wait and
  recheck `readopen`/capacity using `wlock`; commit the full atomic record;
  notify readers and pollers; release the pipe lock. Large writes prepare each
  chunk outside the lock and may return a short count. Pipe reader prepares its
  output range and scratch buffer first, takes `Pipe.lock` to wait/recheck and
  snapshot bytes and uses `copyout_prepared` while the lock is held (the range
  was faulted-in before entry), then consumes/notifies and releases the lock.
  Pipe close takes `Pipe.lock`, changes the
  endpoint predicate, broadcasts the matching wait semaphore and poll event,
  drops the lock, and only then frees backing storage if both final endpoint
  references closed.
- Process console writes take `cons.output_lock`, serializing complete write
  calls. UART input IRQ/poll handling takes `cons.lock` only: it must never
  wait for an output lock held by an interrupted writer on CPU 0. Input echo
  may interleave with process output at character boundaries. A commit notifies
  `cons.sem` and poll waiters while the condition is protected. The wake
  nesting is console predicate → semaphore → scheduler. Syscall preflight
  fault-ins and privatizes console output before taking `cons.lock`; console
  uses only `copyout_prepared` while locked,
  then releases the lock. Empty readers release `cons.lock` before `wait_sem`
  and always recheck the ring after waking. `file_read`/`file_write` drop the
  device inode sleep lock before dispatch, so a blocking console read cannot
  prevent an independent console write.
- Poll checks pipe readiness while holding only the pipe predicate lock, then
  releases it before sleeping on a separate poll semaphore. Wakeups retain at
  most one event token when no waiter exists, broadcast to current waiters,
  and require all waiters to recheck readiness. Timed polls also wake on the
  CPU-0 10 ms clock tick.
- `ipc_stats_fill` supplies live pipe-object count, actual pipe bytes/wait
  attempts through `pipe_stats_fill`, and real console/UART RX/TX bytes.
  `virtio_stats_fill` atomically counts real read/write requests at the
  queue-notify submission point. The aggregate `os_stats` dispatcher must call
  both hooks.

## Event and lifetime invariants

- `post_sem_all_once` wakes all existing waiters but retains at most one token
  if the event precedes the wait. Console line/EOF and pipe predicate changes
  use broadcasts so a second reader/writer cannot be stranded while a
  condition remains true.
- Regular-file reads and writes use `copyout_prepared`/`copyin_prepared` under
  the inode lock. `read`/`write` and every active `readv`/`writev` element
  preflight the complete user range before entering `file_read`/`file_write`.
- Prepared copies only walk resident user PTEs and copy bytes; they never
  fault-in, allocate, or resolve COW. Read destinations are faulted in and
  privatized by syscall preflight before endpoint or inode locks are entered.
- The pipe object's lifetime is owned by the final read/write `File` references
  (including fork/dup references). Active syscalls own a descriptor reference,
  so both endpoints cannot be finally closed and reclaimed underneath an
  active pipe operation.
- Pipe/device OFD offsets are unused. Only regular inode open-file descriptions
  carry seek offsets.

## Independent guest test coverage

`docs/tools/ipc_qtests.py` launches a separate QEMU process and drives the
`ipctest` guest program. It checks TIOCGWINSZ and ioctl errors; empty, ready,
HUP, blocking wake and finite no-fd ppoll; nonblocking empty/full behavior;
4096-byte capacity and atomic all-or-nothing writes; two concurrent 4096-byte
writers are read back as two intact records; reader-close EOF and writer-close
EPIPE wakeups; Ctrl-D buffered-byte preservation and one-shot consumption,
including Ctrl-D arriving when the ring is full; a full 127-byte console ring
submission; CRLF and post-EOF input; shell quoting,
backslash escaping, `$?`, background/list cleanup, semicolon/cd/pwd behavior;
and the touch/redirect/cat/wc/remove workflow. The original `usertests` and
`qtests.py` are not modified by this test addition.

The main-worktree dirty patch reviewed before implementation was
`C:\Users\xy\AppData\Local\Temp\opencode\os-lab-final-main-dirty.patch`
(SHA-256 `570B0676710CB9C7DA6A918E2638A1B0BA68F9456FDEA75A1158704445965F29`).
The branch incorporates its one-shot EOF, CRLF coalescing, EAGAIN/EPIPE, and
atomic-write intent. It replaces the patch's 512-byte stack-buffer logic with
a 4096-byte page-backed ring and does not copy its unrelated VM/FS edits.

## Current WSL-native evidence

- Default course image: `OS_EXTENDED_IMAGE=OFF`, 1000 filesystem blocks, only
  the original course program set installed. The preserved `qtests.py` now
  validates that `cat < console` returns payload and Ctrl-D to the existing
  shell, then executes `echo after-eof` and checks its output and prompt. Two
  consecutive fresh QEMU runs both exited 0 with exactly:

  ```text
  USERTESTS: OK
  MMAPTEST: OK
  SHELL_IO: OK
  FILESYSTEM_SMOKE: OK
  DEVICE_FILE: OK
  CONSOLE_EOF: OK
  ```

  The marker summary is in `docs/logs/a4-original-qtests-course.log`; raw guest
  transcripts for the two runs are `docs/logs/a4-qtests-eof-run-1.log` and
  `docs/logs/a4-qtests-eof-run-2.log`. Both transcripts include
  `cat < console`, the echoed and cat-written `console-read-payload`, the
  existing-shell prompt, `echo after-eof`, its actual `after-eof` output, and
  the following prompt. They were regenerated after prepared-copy
  reconciliation; the same six markers passed twice on that source.
- Extended image: `OS_EXTENDED_IMAGE=ON`, 2048 filesystem blocks, with `ipctest`
  and `tools` installed. `docs/tools/ipc_qtests.py` completed with exact host
  summary `IPC_QTESTS: OK`; its raw PTY guest output (including all PASS lines,
  `$? == 127`, parser recovery, cwd changes, and execution after shell restart)
  is saved in
  `docs/logs/a4-ipc-guest.log`.
- Final independent raw image SHA-256: course profile
  `6dc6b1c276a12dce075346e9c2f80729e02e15f60d0fe437a7f08d34eafda672`;
  extended profile `3acf4df1e287d26a0bbde370490b6876a0c0f22be31b8046cac8aef1f6cde769`.
- In the final source snapshot, the default image allocates 746/908 data
  blocks; the extended image allocates 932/1956, leaving 1024 data blocks for
  tests. A previous 1000-block image with the new programs installed allocated
  924/908 and panicked in the existing max-file usertest. This confirms why
  tools stay in the separate 2048-block profile. The original 1000-block
  profile remains unchanged for the course test suite; A2's additional
  proctest/execprobe payload may raise its use to the reported 858/908 while
  retaining capacity for the 141-block max-file workload.
- The source snapshot at this branch base has a process-helper declaration
  conflict (`kill(int)` versus musl `kill(pid_t,int)`). For isolated builds only,
  the WSL copy renamed that helper to `proc_kill` in `proc.h`/`proc.c` and the
  original kernel unit test callsite. This workaround is not part of A4's
  branch. The branch build must be rerun after the process owner resolves it.
  Prepared-copy verification used that temporary WSL-only helper rename too;
  no change to `proc.h`, `proc.c`, or the official test source is included here.
- A3's linkat/renameat syscall handlers and A2/main's Bonus C syscall dispatcher
  are not present in this isolated base. `ln`/`mv` and the `ps`/`kill`/`sleep`/
  stats tools call their real guest interfaces; they are not marked passing
  until those handlers and the `ipc_stats_fill` and `virtio_stats_fill`
  aggregation calls are integrated and rerun on the extended image. The
  guest's boot disk test emits real VirtIO requests, but the current ABI
  dispatcher does not yet export the counter snapshot to a guest tool in this
  branch base.
