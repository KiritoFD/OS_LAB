# LabFinal Coverage Matrix

Status values are `PASS`, `FAIL`, `NOT RUN`, or `IN PROGRESS`. A PASS requires current source, current command, current log, and the commit SHA that produced it.

## Exact release-commit guest evidence

Commit `dcd3094be4b622d9d1ad2b469e09ab05d0bcb426` was built in native WSL with
separate official and 4096-block extended images. The exact logs are under
`docs/logs/release-20261222T220017Z-1e466a3/`:

- official QEMU: all base Final markers PASS;
- extended QEMU: all base markers, ABI/FD/path/I/O/pipe/VM/proc/Exec/course/FS/
  poll/tools/pressure families PASS;
- process/Exec probe: PASS, including Lab2 20/20;
- every guest marker was emitted by the guest runner and checked by the host
  protocol. These results cover the registered matrix below, not the separate
  release-scale G05–G10 requirements.

## Course items and known defects

Original-test source preservation is audited in `FINAL-ORIGINAL-TESTS.md`; G01 still requires rerunning every original suite on the release commit.

| ID | Requirement | Source owner | Test family/case | Log | Commit | Status |
|---|---|---|---|---|---|---|
| C-FD | File table, path, device, close/chdir | A3 | FD1/FD2/FD3 + official usertests | release official/extended logs | `dcd3094` | PASS for registered suite |
| C-FORK | fork/COW/context/fd/cwd | A2/A1 | Proc + VM fork families | release extended guest log | `dcd3094` | PASS for registered suite |
| C-EXEC | ELF/argv/envp/stack/CLOEXEC/rollback | A2 | Exec/exectest/execprobe | release extended and process probe logs | `dcd3094` | PASS for registered suite |
| C-SHELL | init/sh/cat/mkdir/redirect/pipeline | A4 | Shell/Tools | release official/extended logs | `dcd3094` | PASS for registered suite |
| C-CON | Console editing/EOF/device I/O | A4 | Console PTY family | release official/extended logs | `dcd3094` | PASS for registered suite |
| C-PIPE | Pipe endpoints/blocking/nonblocking/atomicity | A4 | Pipe/poll family | release extended guest log | `dcd3094` | PASS for registered suite |
| C-VM | sbrk/lazy/COW/permissions | A1 | VM1/VM2 | release official/extended logs | `dcd3094` | PASS for registered suite |
| C-MMAP | mmap/munmap/private/shared/fork | A1/A3 | VM3 | release official/extended logs | `dcd3094` | PASS for registered suite |

## Defects D01–D28

| ID | Owner | Required closure evidence | Status |
|---|---|---|---|
| D01 | A1 | Lazy user buffer read/write/readv/writev/pipe/exec succeeds | PASS on 1/2/4 CPUs: `head-3b9c055-20261223T054819Z/extended-cpu{1,2,4}-guest.log` (`io-lazy-vector-pipe`) |
| D02 | A1 | Invalid copyout cannot create an unowned mapping; Exec build path separate | NOT RUN |
| D03 | A1 | Unified VA/permission/overflow/NX checks | NOT RUN |
| D04 | A4 | Ctrl-D event consumed; shell resumes | PASS |
| D05 | A4 | CRLF, ring wrap, full ring and long-line cases | PASS: `head-3b9c055-20261223T054819Z/ipc-guest.log` |
| D06 | A4 | Pipe short read returns available bytes | IN PROGRESS |
| D07 | A4 | Small pipe writes atomic/all-or-nothing | PASS |
| D08 | A4 | Wait/wakeup close race and no lost wakeups | NOT RUN |
| D09 | A3 | Closed in-range F_DUPFD/F_DUPFD_CLOEXEC returns EBADF | PASS |
| D10 | A2 | wait4 ABI, pid selection, WNOHANG, status and ECHILD/EFAULT | PASS: `head-3b9c055-20261223T054819Z/extended-cpu4-guest.log` (`proctest: all tests succeeded`) |
| D11 | A4 | poll/ppoll events, readiness, timeout, count and invalid fd | PASS: `head-3b9c055-20261223T054819Z/extended-cpu4-guest.log` and `ipc-guest.log` |
| D12 | A4 | ioctl invalid request returns error; winsize output validated | PASS: `head-3b9c055-20261223T054819Z/extended-cpu4-guest.log` and `ipc-guest.log` |
| D13 | A3 | F_GETFL access mode and shared OFD state are correct | PASS: child `F_SETFL` through dup/fork is visible through the parent OFD; access mode remains `O_RDWR` (`d14-closed-20261223T110856Z/guest.log`) |
| D14 | A3 | FD/file-table exhaustion has full rollback/no side effect | PASS: failed `open(O_TRUNC)` preserves contents; `pipe2` with 0/1 free slots preserves output and recovers after release (`d14-closed-20261223T110856Z/guest.log`) |
| D15 | A1 | Per-process VMA hole allocator reuses mappings | PASS |
| D16 | A1 | Untouched shared-anonymous fork pages share one backing object | PASS |
| D17 | A1/A3 | 64-bit mmap validation and fd/protection/overflow cases | IN PROGRESS |
| D18 | A1 | sbrk/VMA collision and break overflow checks | PASS: `head-3b9c055-20261223T054819Z/extended-cpu4-guest.log` covers overflow, underflow, fixed-VMA collision and unchanged break |
| D19 | A1/A3 | Shared file writeback/EOF/error behavior | PASS: exact-commit 1/2/4 CPU runs cover mapped truncate routes, EOF-gap extension coherence, inode-wide fsync, and ENOSPC from `fsync`/`msync`/`munmap` with retry (`head-3b9c055-20261223T054819Z/extended-cpu{1,2,4}-guest.log`) |
| D20 | A1 | VMA split OOM does not partially commit | NOT RUN |
| D21 | A3 | Transaction/inode/cache lock order under pressure | IN PROGRESS: full-disk indirect allocation double-release fixed; shared-writeback ENOSPC retry and pressure suite pass (`d14-closed-20261223T110856Z/guest.log`) |
| D22 | A3/A4 | Device waits and pipe OFD offset behavior are safe | NOT RUN |
| D23 | A5 | Harness rejects echo-only/failure/timeout/panic cases | PASS |
| D24 | A5 | Independent/reused image policies and hashes are verified | IN PROGRESS |
| D25 | A2 | Full user context/TLS/FP-SIMD isolation or documented equivalent | PASS |
| D26 | A2/A3 | OOM/ENOSPC/invalid input failure recovery | NOT RUN |
| D27 | A5 | Reports/logs match current release implementation | IN PROGRESS |
| D28 | A1/A3 | Mapping/inode lifecycle, truncate/unlink and cache identity | IN PROGRESS: mapped truncate routes, EOF-gap extension coherence, unlink/path recreation isolation and live child mapping pass; inode-slot reuse and post-truncate whole-page fault remain (`head-3b9c055-20261223T054819Z/extended-cpu4-guest.log`) |

## Bonus groups

| Group | Items | Status |
|---|---|---|
| BA1–BA11 | A3 | Registered FS/FD extension families and boundary cases | PARTIAL: registered cases PASS; full BA evidence matrix pending |
| BB1–BB8 | A1 | VM bonus, permissions, backing and statistics cases | PARTIAL: registered cases PASS; full BB evidence matrix pending |
| BC | A2/A4 | Versioned stats/process syscalls and real guest tools | PARTIAL: ABI/process/tools cases PASS; full BC tool/error matrix pending |

## Gates G00–G11

| Gate | Status | Current evidence |
|---|---|---|
| G00–G11 | IN PROGRESS | Exact G02 and registered G03/G04 evidence PASS at `dcd3094`; G01 serial run and release-scale G05–G11 remain in progress. See `FINAL-VALIDATION.md`. |

## A5 baseline and executable extension inventory

The machine-readable registry is [`docs/tools/final-test-cases.json`](tools/final-test-cases.json).
Every `finaltests` case runs in a guest child and its parent emits a result only
after `waitpid` confirms the child exit code. Guest family output includes
`GUEST_CASE`, `GUEST_FAMILY`, and `GUEST_EXIT_STATUS`; the host protocol
requires these records plus the expected case IDs.

| Family / case IDs | Requirements exercised | Implementation | Status / evidence |
|---|---|---|---|
| ABI: `abi-layout`, `stats-proc-snapshot` | frozen AArch64 stats/proc-info structure size/offsets; real versioned stats and process-info snapshots, invalid version/size/pointer/PID errors | `finaltests abi`; `src/user/finaltests/main.c`; registry ABI table | PASS: `docs/logs/abi-runtime-20261223T013545Z/` reports both guest cases PASS |
| FD: `fd-dup-offset`, `fd-flags-closed`, `fd-limit-recovery`, `fd-append-shared-status`, `fd-ofd-shared-flags`, `fd-exhaustion-rollback` | shared/independent OFD offsets; CLOEXEC/EBADF; EMFILE recovery; shared `F_SETFL` across dup/fork without changing access mode; failed open/pipe2 rollback, output preservation and subsequent recovery | `finaltests fd` plus `fdtest` | PASS: `docs/logs/d14-closed-20261223T110856Z/guest.log` |
| Path: `path-dirfd`, `path-dot-parent` | `mkdirat/openat/unlinkat` relative-dirfd lifecycle; dot/dot-dot and directory open | `finaltests path` | PASS: exact extended guest log |
| I/O: `io-zero-length`, `io-pread-pwrite-offset` | zero-length null buffers; positional I/O without shared offset mutation | `finaltests io` | PASS: exact extended guest log |
| Pipe: `pipe-nonblock-empty`, `pipe-nonblock-full`, `pipe-small-nonblock-atomic`, `pipe-epipe`, `pipe-buffered-eof`, `pipe-invalid-flags` | EAGAIN on empty/full pipe; a 64-byte nonblocking write with only 32 free bytes must leave the 4064-byte prefix unchanged; buffered EOF, EPIPE, invalid flags | `finaltests pipe` | PASS: exact extended guest log |
| Pipe: `pipe-atomic-small` | two concurrent 64-byte writes must remain indivisible while buffer is near full | `finaltests pipe` | PASS: exact extended guest log |
| VM: `vm-anonymous-cow` | anonymous mapping zero-fill, fork isolation and munmap; course `mmaptest` also requires A1 marker for lazy buffers, cross-page preflight, mprotect, DONTNEED, msync, shared-anon fork, guard/NX, hole reuse and fixed mappings | `finaltests vm`; `qtests.py` requires `vm_bonus_test: OK` | PASS: registered cases and bonus marker observed |
| Proc: `proc-wait-status` | WNOHANG, child exit code, repeated wait/ECHILD | `finaltests proc` | PASS: exact extended guest log |
| Exec: `exec-argv-env-cloexec`, `exec-failure-preserves-fd` | argv/envp, non-CLOEXEC retention, CLOEXEC close, failed exec preserves old fd | `finaltests exec` | PASS: exact extended guest log |
| FS: `fs-unlink-open`, `fs-truncate-zero-growth`, `fs-shared-truncate-coherence`, `fs-shared-fsync-inode`, `fs-shared-fsync-enospc` | open-unlink lifetime; `ftruncate`/`O_TRUNC`/path `truncate`; live alias shrink/regrow; descriptor extension after mapped writes beyond EOF; unlink/path recreation isolation; inode-wide `fsync`; `ENOSPC` from fsync/msync/munmap and retry | `finaltests fs`; `mmaptest` shared-file regression | PASS on exact commit `3b9c055`: `docs/logs/head-3b9c055-20261223T054819Z/extended-cpu4-guest.log` |
| IPC / Console | CRLF, ring wrap, full and long input recovery; `ppoll` timeout/readiness/errors; ioctl errors and winsize | `ipctest`; `docs/tools/ipc_qtests.py` | PASS on exact commit `3b9c055`: `docs/logs/head-3b9c055-20261223T054819Z/ipc-guest.log` |
| Poll: `poll-pipe-ready`, `poll-pipe-hup` | empty/readable readiness and writer-closed HUP | `finaltests poll` | PASS: exact extended guest log |
| Tools: `tools-commands` | stats/process commands and real filesystem utility aliases | `finaltests tools` | PASS: exact extended guest log |
| Pressure: `pressure-resources-1000` | 1000 create/write/read/close/unlink and pipe lifecycles | `finaltests pressure` | PASS: exact extended guest log |
| Image capacity: official and extended | root directory, direct/indirect data blocks, inode count and per-file maximum; preserve 1000-block official image and fit 4096-block extension image | `mkfs` preflight; `image_capacity_test.py`; release image logs | Host scenarios PASS; exact official and extended release images built and booted |
| Harness negative tests | echo-only, missing marker, guest failure, panic, unexpected QEMU error, timeout, abnormal host exit; guest/host/registry ID equality | `docs/tools/qtest_harness_selftest.py` | PASS: `docs/logs/harness-selftest-1e466a3.log` |

The upstream snapshots and exact byte hashes are produced by
`docs/tools/compare_upstream.py`; current extensions remain separate from the
frozen blobs. Guest crash hooks, broad deterministic allocation failure
injection and long-pressure counter snapshots remain open; they are not
represented as passing test cases. The versioned stats and process-info
syscalls have implementations and registered guest coverage, but their full
error/resource matrix remains incomplete. Exact host Mock verification at the
release source reports cache 23/23, inode 8/8, file I/O and file-table
concurrency/exhaustion PASS, plus 22/22 crash cuts; logs are under
`docs/logs/host-fs-20261222T213002Z/`. These host results do not substitute for
guest crash/recovery testing.

The patch reuse audit and original-test preservation record is
[`docs/FINAL-TEST-PRESERVATION.md`](FINAL-TEST-PRESERVATION.md).
