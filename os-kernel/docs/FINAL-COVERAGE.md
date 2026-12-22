# LabFinal Coverage Matrix

Status values are `PASS`, `FAIL`, `NOT RUN`, or `IN PROGRESS`. A PASS requires current source, current command, current log, and the commit SHA that produced it.

## Course items and known defects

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

| IDs | Status | Evidence |
|---|---|---|
| D09 | PASS | `fdtest` closed-FD F_DUPFD/F_DUPFD_CLOEXEC; `a3-qemu.log`. |
| D13 | PASS | `filesystem_bonus_test` F_GETFL/F_SETFL access/status; `a3-qemu.log`. OFD serialization in `file.c`. |
| D14 | PASS | `filesystem_bonus_test` EMFILE before O_TRUNC/O_CREAT; existing data/name assertions; `a3-qemu.log`. |
| D21 | PASS (host regression) | `file_io_test:test_write_truncate_lock_order`, concurrent writers/truncate all joined; `a3-file-io.log`. |
| D22 | PASS (source + guest device test) | Device inode dispatch drops inode lock before console I/O; `DEVICE_FILE` marker in `a3-qemu.log`. |
| D26 | IN PROGRESS | `file_io_test:test_no_space_recovery` and guest EMFILE recovery; `a3-file-io.log`, `a3-qemu.log`. Additional inode/cache multi-resource exhaustion remains. |
| D28 | IN PROGRESS | truncate/block reclaim tests; shared-map alias truncate/sync hook pending VM owner. |
| Other D IDs | IN PROGRESS | Owned by other subsystem worktrees. |

## Bonus groups

| Group | Items | Status |
|---|---|---|
| BA | BA1–BA11 enhanced Unix filesystem | IN PROGRESS; QEMU `FILESYSTEM_BONUS: OK`, host FS suite PASS; shared-page hooks and rename crash injection open |
| BB | BB1–BB8 complete VM mapping | NOT STARTED |
| BC | observability, process control and user tools | NOT STARTED |

## Gates G00–G11

| Gate | Status | Current evidence |
|---|---|---|
| G00–G11 | NOT RUN on this release | No final release commit exists yet. |
