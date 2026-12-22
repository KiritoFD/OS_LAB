# LabFinal G00–G11 Worklog

## M0 — baseline and ownership

| Field | Value |
|---|---|
| Specification | `spec.md`, version 2026-12-22/v1.0 |
| Main HEAD at start | `1f40ee0` (`clear`) |
| Recent functional base | `feb75d4` |
| User dirty files preserved | `src/fs/file.c`, `src/fs/pipe.c`, `src/kernel/console.c`, `src/kernel/console.h`, `src/kernel/paging.c`, `src/kernel/paging.h`, `src/kernel/syscall.c`, `src/kernel/sysfile.c`, `src/user/usertests/main.c` |
| Current known failure | Dirty snapshot build stops in `paging.c`: `shared_page_get` used before static declaration with `-Werror` |
| Baseline verification | `../../logs/baseline-verify.log`; failed at pre-existing `sysproc.c` vs musl `kill(pid_t,int)` prototype conflict before VM source was reached |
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
| A2 Process/Exec | D10, D25–26 process; Exec/Bonus C process control | `final/proc` | `d7b1182`; `docs/logs/proc-validation-summary.log` |
| A3 FS/FD | D09, D13–14, D21–22, D26, D28 FS; BA1–BA11 | pending | pending |
| A4 IPC/Shell | D04–08, D11–12, D22 IPC; Pipe/Console/Poll/tools | pending | pending |
| A5 Verification | D23–24, D27; harness, tests, documents and evidence | pending | pending |

### A1 VM worktree handoff

- Branch: `final/vm`; shared ABI commit `c488eb8` and lock-order contract `6798f9f` are included. VM syscalls are isolated in `src/kernel/sysvm.c`; `sysfile.c` is restored to its baseline content. No syscall numbers were changed.
- Preserved dirty-main patch SHA-256: `570B0676710CB9C7DA6A918E2638A1B0BA68F9456FDEA75A1158704445965F29`.
- Selected the patch's goal—faulting legal lazy VMAs in for syscall buffers—and replaced its direct `resolve_user_page` implementation with full-range `vm_check_range`/`vm_prepare_user_range` and shared `vm_ensure_page`. The implementation validates every byte range before fault-in, resolves private COW/shared file write faults, and limits no-VMA access to the resident bootstrap page at VA 0. The patch's syscall-side `user_readable`/`user_writeable` change is superseded by these calls; its attempted page-fault rewrite is superseded by permission-aware `pgfault_handler`. The missing static declaration is fixed by an explicit forward declaration in `paging.c`.
- VM lock audit is recorded in `FINAL-INTERFACES.md`. VM-owned shared-page paths do not nest the registry lock with allocation, inode locking, transaction waits, or I/O. The existing inode→shared-registry callback and inode→`begin_op` ordinary-write paths are recorded as A3 exceptions.
- Focused regressions were added to the existing `mmaptest`: untouched lazy read/write buffers, invalid and cross-page copyout without page creation, mprotect split/restore and backing-right rejection, msync, private/shared-anonymous DONTNEED, unresident shared-anonymous fork, per-process hole reuse, and child-isolated stack-guard/NX faults.
- WSL-native snapshot/build/image path: `/tmp/os-lab-final-vm/{src,build-a1,logs}`. `ninja -C /tmp/os-lab-final-vm/build-a1 src/kernel/CMakeFiles/kernelx.dir/paging.c.o src/kernel/CMakeFiles/kernelx.dir/pt.c.o src/kernel/CMakeFiles/kernelx.dir/syscall.c.o src/kernel/CMakeFiles/kernelx.dir/sysfile.c.o src/kernel/CMakeFiles/kernelx.dir/exec.c.o src/aarch64/CMakeFiles/aarch64.dir/trap.c.o mmaptest` passed with `-Werror` and linked the test executable (`../../logs/owned-final-compile.log`). `BUILD_DIR=/tmp/os-lab-final-vm/build-a1 JOBS=4 bash scripts/build.sh` remains blocked in unowned `sysproc.c` by the existing `kill(int)` vs musl `kill(pid_t,int)` declaration conflict (`../../logs/final-build.log`). No QEMU run was possible before that integration blocker.
- After extracting the mmap/munmap/mprotect/msync/madvise wrappers from `sysfile.c` into the A1-owned `sysvm.c`, `ninja -C /tmp/os-lab-final-vm/build-a1 src/kernel/CMakeFiles/kernelx.dir/sysfile.c.o src/kernel/CMakeFiles/kernelx.dir/sysvm.c.o mmaptest` passed; evidence is `../../logs/sysvm-compile.log`.
- Remaining cross-owner issue: D28 truncate/O_TRUNC invalidation and stale shared-page handling need the A3 inode truncate/size notification hook. VM mappings retain the inode/file lifetime across close/unlink, and shared writeback clips to current EOF, but truncate coherence is not claimed complete.

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

### A2 Process/Exec handoff

- Source commit: `d7b1182` on `final/proc`; ABI and lock-order commits in this branch are `8ea73da` and `4547c40`. The wait-header compile fix is `773e79c`.
- Clean build and QEMU ran only in WSL-native `/tmp/os-lab-final-proc`; image/build did not use the `/mnt/c` worktree.
- Official QEMU markers: `USERTESTS`, `MMAPTEST`, `SHELL_IO`, `FILESYSTEM_SMOKE`, `DEVICE_FILE`, and `CONSOLE_EOF` all pass. Independent `proctest` and `execprobe` pass; raw outputs are under `docs/logs/proc-*`.
- ABI: Linux AArch64 173/129/101 for `getppid`/`kill`/`nanosleep`, 115 for `clock_nanosleep`, and frozen custom 501/502. `pstat=500` remains unchanged. `wait4` accepts `-1`/positive PID, WNOHANG and null rusage; non-null rusage, process-group PID forms and unsupported flags return errors. `kill` supports only sig 0/TERM/KILL; signal-mask updates return EINVAL, and full handlers are not implemented.
- Synchronization: process tree/registry/timed-sleep list and process counters use `sched_lock`; the PID bitmap retains its separate `pid_lock` and never nests under a reverse-order path. `os_proc_info` copies scalar fields to a kernel snapshot while locked, then copies to userspace after unlocking. Kill publishes signal before a release-store of `killed`; trap/scheduler readers use acquire loads.
- Scope limits: no full POSIX signal delivery/handler/mask or process groups; non-null `wait4` rusage is rejected. The independent test exercises normal memory/resource errors and rollback but does not force allocator exhaustion. `exec.c` currently copies only resident argv/envp pages; lazy/unfaulted argument pages require the VM owner’s shared range-preparation API before D01/Exec can be considered closed. Static `ET_EXEC` only; `ET_DYN`, interpreter and dynamic segments return `ENOEXEC`.

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M0 baseline/spec/interfaces | IN PROGRESS | this file, `FINAL-COVERAGE.md`, `FINAL-INTERFACES.md` |
| M1 root-cause fixes | NOT STARTED | pending |
| M2 kernel consistency | NOT STARTED | pending |
| M3 Bonus A/B/C | NOT STARTED | pending |
| M4 reliability/performance | NOT STARTED | pending |
| M5 release G00–G11 | NOT STARTED | pending |
