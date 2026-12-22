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
| D01–D28 | IN PROGRESS | Baseline audit in `spec.md`; each item must be split into a named executable case before closure. |

## Bonus groups

| Group | Items | Status |
|---|---|---|
| BA | BA1–BA11 enhanced Unix filesystem | NOT STARTED |
| BB | BB1–BB8 complete VM mapping | NOT STARTED |
| BC | observability, process control and user tools | NOT STARTED |

## Gates G00–G11

| Gate | Status | Current evidence |
|---|---|---|
| G00–G11 | NOT RUN on this release | No final release commit exists yet. |
