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
| A1 VM | D01–03, D15–20, D28 VM; BB1–BB8 | `final/vm` | `3d79c84`, `cd99f24`, `59bfb26`, current sentinel fix pending; native compile passes, merged QEMU regression reaches section-fork marker |
| A2 Process/Exec | D10, D25–26 process; Exec/Bonus C process control | pending | pending |
| A3 FS/FD | D09, D13–14, D21–22, D26, D28 FS; BA1–BA11 | pending | pending |
| A4 IPC/Shell | D04–08, D11–12, D22 IPC; Pipe/Console/Poll/tools | pending | pending |
| A5 Verification | D23–24, D27; harness, tests, documents and evidence | pending | pending |

### A1 VM worktree handoff

- Branch: `final/vm`; shared ABI commit `c488eb8` and lock-order contract `6798f9f` are included. VM syscalls are isolated in `src/kernel/sysvm.c`; `sysfile.c` is restored to its baseline content. No syscall numbers were changed.
- Preserved dirty-main patch SHA-256: `570B0676710CB9C7DA6A918E2638A1B0BA68F9456FDEA75A1158704445965F29`.
- Selected the patch's goal—faulting legal lazy VMAs in for syscall buffers—and replaced its direct `resolve_user_page` implementation with full-range `vm_check_range`/`vm_prepare_user_range` and shared `vm_ensure_page`. The implementation validates every byte range before fault-in, resolves private COW/shared file write faults, and limits no-VMA access to the resident bootstrap page at VA 0. The patch's syscall-side `user_readable`/`user_writeable` change is superseded by these calls; its attempted page-fault rewrite is superseded by permission-aware `pgfault_handler`. The missing static declaration is fixed by an explicit forward declaration in `paging.c`.
- VM lock audit is recorded in `FINAL-INTERFACES.md`. VM-owned shared-page paths do not nest the registry lock with allocation, inode locking, transaction waits, or I/O. The existing inode→shared-registry callback and inode→`begin_op` ordinary-write paths are recorded as A3 exceptions.
- Focused regressions were added to the existing `mmaptest`: untouched lazy read/write buffers, invalid and cross-page copyout without page creation using `os_stats_v1.page_free`, mprotect split/restore and backing-right rejection, msync, private-file write isolation, private/shared-anonymous DONTNEED including a live fork alias, partial-EOF zero fill/full-page-beyond-EOF fault, middle-page unmap, per-process hole reuse, touched 10,000-cycle VMA/page-table reuse, and child-isolated stack-guard/NX faults.
- Integration review fixes: file mmap rejects `offset + PAGE_ALIGN(length)` overflow; `MADV_DONTNEED` drops the current PTE reference for shared-anonymous pages while retaining the backing-object reference; test covers the subsequent refault and file-backed private write isolation. Added partial-file-page zero-tail and full-page-beyond-EOF fault cases, a middle-page unmap test, and a touched 10,000-cycle mmap/unmap address/physical-page reuse test.
- `page_free`/`page_total` are filled from allocator state protected by `page_lock`: total is `[aligned kernel end, PHYSTOP)`, free is the never-issued bump suffix plus reclaimed free-list count. `left_page_cnt()` is explicitly documented as legacy bump-only. Empty lower-level page-table branches are invalidated before their table frames are returned; L0 roots remain until pgdir teardown.
- Inode/endpoint-locked data paths now use `copyin_prepared`/`copyout_prepared` (resident-only checks), covering file, pipe and console I/O. Exec also uses prepared vector-pointer copies after preflight. `copyout_build` now requires the explicit `ST_BUILD` authorization; A2 integration must set that flag on the new stack VMA before argv/envp/auxv copies and clear it after construction.
- A2's published trap hunk already passes `ec == ESR_EC_IABORT_EL0` to `pgfault_handler` and retains atomic killed-state/`exit_signal` handling. Preserve that hunk in the unified trap file. A2's current Exec stack registration is early enough but its current section flag must include `ST_BUILD` as above.
- WSL-native snapshot/build/image path: `/tmp/os-lab-final-vm/{src,build-a1,logs}`. `ninja -C /tmp/os-lab-final-vm/build-a1 src/kernel/CMakeFiles/kernelx.dir/paging.c.o src/kernel/CMakeFiles/kernelx.dir/pt.c.o src/kernel/CMakeFiles/kernelx.dir/syscall.c.o src/kernel/CMakeFiles/kernelx.dir/sysfile.c.o src/kernel/CMakeFiles/kernelx.dir/exec.c.o src/aarch64/CMakeFiles/aarch64.dir/trap.c.o mmaptest` passed with `-Werror` and linked the test executable (`../../logs/owned-final-compile.log`). `BUILD_DIR=/tmp/os-lab-final-vm/build-a1 JOBS=4 bash scripts/build.sh` remains blocked in unowned `sysproc.c` by the existing `kill(int)` vs musl `kill(pid_t,int)` declaration conflict (`../../logs/final-build.log`). No QEMU run was possible before that integration blocker.
- After extracting the mmap/munmap/mprotect/msync/madvise wrappers from `sysfile.c` into the A1-owned `sysvm.c`, `ninja -C /tmp/os-lab-final-vm/build-a1 src/kernel/CMakeFiles/kernelx.dir/sysfile.c.o src/kernel/CMakeFiles/kernelx.dir/sysvm.c.o mmaptest` passed; evidence is `../../logs/sysvm-compile.log`.
- Final review changes have a fresh owned-object compile record at `../../logs/review-final-compile.log`: paging/memory/page-table/Exec/sysvm/console, FS file/pipe, trap/sysfile, and linked `mmaptest` all compiled with `-Werror`. This is a compile-only check; `mmaptest` and QEMU remain NOT RUN while the full kernel build is blocked by the unowned `sysproc.c` `kill` declaration conflict.
- M1 merged-snapshot root cause: the integration index tree `b914ca61182178033d0a06b1528bc9eaa0135c72` used the legacy `_for_in_list` macro that executes the circular sentinel body once. GDB on the exact image stopped in `file_dup(f=0x1000000)` from `section_hold_backing` → `copy_sections` → `fork` → `sys_clone`. The `ListNode` sentinel was passed to `container_of(..., struct section, stnode)`; its fake `fp` field is the adjacent `pgdir.mmap_hint`, initialized to `0x1000000`. Writing `f->ref` thus faulted at `0x1000004`. Full trace and field dump: `../../logs/m1-filedup-root-cause.md`.
- Permanent fix changes `_for_in_list` to stop before the sentinel and adds defensive sentinel skips before every `container_of` in `section_at`, split reservation, both nested merge loops, shared sync, copy, both sbrk scans, and all three `sysvm` VMA scans. Added `section_fork_test` to exercise an inode-backed and anonymous VMA through fork/COW.
- Merged WSL-native QEMU after sentinel fix: `init: environment verified`, `USERTESTS: OK`, and `section_fork_test: OK`; no kernel page fault/panic. `qtests.py` then reports FAIL at the later `vm_bonus_test` because this staged integration snapshot has no syscall 501 (`Unknown syscall 501`). Thus the crash regression passes, but the complete qtests suite is **not PASS**. Logs: `../../logs/m1-sentinel-qtests-guest.log`, `m1-sentinel-qtests-host.log`; image build: `m1-sentinel-image.log`.
- Remaining cross-owner issue: D28 truncate/O_TRUNC invalidation and stale shared-page handling need the A3 inode truncate/size notification hook. VM mappings retain the inode/file lifetime across close/unlink, and shared writeback clips to current EOF, but truncate coherence is not claimed complete.

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks and field ownership. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M0 baseline/spec/interfaces | IN PROGRESS | this file, `FINAL-COVERAGE.md`, `FINAL-INTERFACES.md` |
| M1 root-cause fixes | NOT STARTED | pending |
| M2 kernel consistency | NOT STARTED | pending |
| M3 Bonus A/B/C | NOT STARTED | pending |
| M4 reliability/performance | NOT STARTED | pending |
| M5 release G00–G11 | NOT STARTED | pending |
