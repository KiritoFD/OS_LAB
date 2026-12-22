# LabFinal G00–G11 Worklog

## M0 — baseline and ownership

| Field | Value |
|---|---|
| Specification | `spec.md`, version 2026-12-22/v1.0 |
| Main HEAD at start | `1f40ee0` (`clear`) |
| Recent functional base | `feb75d4` |
| User dirty files preserved | `src/fs/file.c`, `src/fs/pipe.c`, `src/kernel/console.c`, `src/kernel/console.h`, `src/kernel/paging.c`, `src/kernel/paging.h`, `src/kernel/syscall.c`, `src/kernel/sysfile.c`, `src/user/usertests/main.c` |
| Current known failure | Dirty snapshot build stops in `paging.c`: `shared_page_get` used before static declaration with `-Werror` |
| Official prior proof | Historical only; must be rerun on final integration commit |

### Rules

- Main Agent owns cross-module interfaces, lock order, integration and final release.
- Worktree agents own only their listed source areas and must commit code, tests, evidence and handoff notes.
- No raw disk image is shared between concurrent QEMU runs.
- No user dirty file is reset, stashed destructively, overwritten, or silently included in a release commit.

## Agent assignments

| Agent | Ownership | Worktree | Commit/evidence |
|---|---|---|---|
| A1 VM | D01–03, D15–20, D28 VM; BB1–BB8 | pending | pending |
| A2 Process/Exec | D10, D25–26 process; Exec/Bonus C process control | pending | pending |
| A3 FS/FD | D09, D13–14, D21–22, D26, D28 FS; BA1–BA11 | pending | pending |
| A4 IPC/Shell | D04–08, D11–12, D22 IPC; Pipe/Console/Poll/tools | pending | pending |
| A5 Verification | D23–24, D27; harness, tests, documents and evidence | pending | pending |

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M0 baseline/spec/interfaces | IN PROGRESS | this file, `FINAL-COVERAGE.md`, `FINAL-INTERFACES.md` |
| M1 root-cause fixes | NOT STARTED | pending |
| M2 kernel consistency | NOT STARTED | pending |
| M3 Bonus A/B/C | NOT STARTED | pending |
| M4 reliability/performance | NOT STARTED | pending |
| M5 release G00–G11 | NOT STARTED | pending |
