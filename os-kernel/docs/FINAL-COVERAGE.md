# LabFinal Coverage Matrix

Status values are `PASS`, `FAIL`, `NOT RUN`, or `IN PROGRESS`. A PASS requires current source, current command, current log, and the commit SHA that produced it.

## Course items and known defects

Original-test source preservation is audited in `FINAL-ORIGINAL-TESTS.md`; G01 still requires rerunning every original suite on the release commit.

| ID | Requirement | Source owner | Test family/case | Log | Commit | Status |
|---|---|---|---|---|---|---|
| C-FD | File table, path, device, close/chdir | A3 | FD1/FD2/FD3 + official usertests | pending | pending | IN PROGRESS |
| C-FORK | fork/COW/context/fd/cwd | A2/A1 | Proc + VM fork families | pending | pending | IN PROGRESS |
| C-EXEC | ELF/argv/envp/stack/CLOEXEC/rollback | A2 | Exec/exectest/execprobe | pending | pending | IN PROGRESS |
| C-SHELL | init/sh/cat/mkdir/redirect/pipeline | A4 | Shell/Tools | pending | pending | IN PROGRESS |
| C-CON | Console editing/EOF/device I/O | A4 | Console PTY family | pending | pending | IN PROGRESS |
| C-PIPE | Pipe endpoints/blocking/nonblocking/atomicity | A4 | Pipe/poll family | pending | pending | IN PROGRESS |
| C-VM | sbrk/lazy/COW/permissions | A1 | VM1/VM2 | pending | pending | IN PROGRESS |
| C-MMAP | mmap/munmap/private/shared/fork | A1/A3 | VM3 | pending | pending | IN PROGRESS |

## Defects D01–D28

| ID | Owner | Required closure evidence | Status |
|---|---|---|---|
| D01 | A1 | Lazy user buffer read/write/readv/writev/pipe/exec succeeds | NOT RUN |
| D02 | A1 | Invalid copyout cannot create an unowned mapping; Exec build path separate | NOT RUN |
| D03 | A1 | Unified VA/permission/overflow/NX checks | NOT RUN |
| D04 | A4 | Ctrl-D event consumed; shell resumes | NOT RUN |
| D05 | A4 | CRLF, ring wrap, full ring and long-line cases | NOT RUN |
| D06 | A4 | Pipe short read returns available bytes | NOT RUN |
| D07 | A4 | Small pipe writes atomic/all-or-nothing | NOT RUN |
| D08 | A4 | Wait/wakeup close race and no lost wakeups | NOT RUN |
| D09 | A3 | Closed in-range F_DUPFD/F_DUPFD_CLOEXEC returns EBADF | NOT RUN |
| D10 | A2 | wait4 ABI, pid selection, WNOHANG, status and ECHILD/EFAULT | NOT RUN |
| D11 | A4 | poll/ppoll events, readiness, timeout, count and invalid fd | NOT RUN |
| D12 | A4 | ioctl invalid request returns error; winsize output validated | NOT RUN |
| D13 | A3 | F_GETFL access mode and shared OFD state are correct | NOT RUN |
| D14 | A3 | FD/file-table exhaustion has full rollback/no side effect | NOT RUN |
| D15 | A1 | Per-process VMA hole allocator reuses mappings | NOT RUN |
| D16 | A1 | Untouched shared-anonymous fork pages share one backing object | NOT RUN |
| D17 | A1/A3 | 64-bit mmap validation and fd/protection/overflow cases | NOT RUN |
| D18 | A1 | sbrk/VMA collision and break overflow checks | NOT RUN |
| D19 | A1/A3 | Shared file writeback/EOF/error behavior | NOT RUN |
| D20 | A1 | VMA split OOM does not partially commit | NOT RUN |
| D21 | A3 | Transaction/inode/cache lock order under pressure | NOT RUN |
| D22 | A3/A4 | Device waits and pipe OFD offset behavior are safe | NOT RUN |
| D23 | A5 | Harness rejects echo-only/failure/timeout/panic cases | NOT RUN |
| D24 | A5 | Independent/reused image policies and hashes are verified | NOT RUN |
| D25 | A2 | Full user context/TLS/FP-SIMD isolation or documented equivalent | NOT RUN |
| D26 | A2/A3 | OOM/ENOSPC/invalid input failure recovery | NOT RUN |
| D27 | A5 | Reports/logs match current release implementation | NOT RUN |
| D28 | A1/A3 | Mapping/inode lifecycle, truncate/unlink and cache identity | NOT RUN |

## Bonus groups

| Group | Items | Status |
|---|---|---|
| BA1–BA11 | A3 | Each function has guest behavior, errno/boundary/resource test and log | NOT STARTED |
| BB1–BB8 | A1 | Each mapping/permission/backing/stat feature has guest behavior and log | NOT STARTED |
| BC | A2/A4 | Versioned stats/process syscalls and real guest tools | NOT STARTED |

## Gates G00–G11

| Gate | Status | Current evidence |
|---|---|---|
| G00–G11 | NOT RUN on this release | No final release commit exists yet. |
