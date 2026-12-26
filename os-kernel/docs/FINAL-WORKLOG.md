# LabFinal G00–G11 Worklog

## M0 — baseline and ownership

| Field | Value |
|---|---|
| Specification | `spec.md`, version 2026-12-22/v1.0 |
| Main HEAD at start | `1f40ee0` (`clear`) |
| Main HEAD after initial M0/interface freeze | `6798f9fd987af21d973f4d197408cf1c51bd47b4` |
| Main documentation HEAD after M0 state records | `e567a0c` |
| Recent functional base | `feb75d4` |
| Upstream final ref | `1715f9b9df06add448bc58c4ab37def818a3d296` (`rfieldsy/OS-26Fall-FDU`, `final`) |
| Current public course-doc ref | `JiaXtian/OS-26Fall-FDU.github.io`, `main` (`b9458b5766d5268cc8c9fe96307c3cd911a2d8ed`) |
| Course page checked | `https://raw.githubusercontent.com/JiaXtian/OS-26Fall-FDU.github.io/main/docs/lab/lab-final.md` |
| Course docs retrieval result | Hosted `/lab` URL returned 404; the public raw LabFinal source was retrieved successfully and says the existing score/tasks are retained |
| User dirty files preserved | `src/fs/file.c`, `src/fs/pipe.c`, `src/kernel/console.c`, `src/kernel/console.h`, `src/kernel/paging.c`, `src/kernel/paging.h`, `src/kernel/syscall.c`, `src/kernel/sysfile.c`, `src/user/usertests/main.c` |
| User untracked entries preserved | `_upstream/course_docs/`, `_upstream/mergetest/`, `_upstream/repo/`, `cave.zip`, `contest/`, `kernel/` |
| Current known failure | Dirty snapshot build stops in `paging.c`: `shared_page_get` used before static declaration with `-Werror` |
| Official prior proof | Historical only; must be rerun on final integration commit |
| M0 execution-plan commit | `c977f51` |
| Dirty patch backup | `C:\Users\xy\AppData\Local\Temp\opencode\os-lab-final-main-dirty.patch`; SHA-256 `570B0676710CB9C7DA6A918E2638A1B0BA68F9456FDEA75A1158704445965F29` |
| WSL toolchain | Ubuntu 24.04 WSL2; aarch64-linux-gnu-gcc 13.3.0; CMake 3.28.3; Ninja 1.11.1; QEMU 8.2.2; kernel `6.18.58.1-microsoft-standard-WSL2` |

### M0 baseline reproduction

The current main worktree snapshot was copied to WSL native storage at `/tmp/os-lab-final-dirty-baseline/os-kernel`; `libc` was built first, then:

```text
cmake --build build --target image -j4
```

Result: FAIL, before image generation. `docs/logs/m0-dirty-build.log` records the real compiler output: `paging.c` reports an implicit declaration of `shared_page_get`, followed by `static declaration ... follows non-static declaration` and `-Werror` termination. No QEMU result is claimed for this dirty snapshot.

### Clean integration baseline

The tracked integration worktree is `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-integration` (created from tracked docs baseline `32002003f8a2403507b26398a6efb44eaf7fadb3`); its build and generated image are isolated from the main worktree and all agents. `libc` built successfully, then `cmake --build build --target image -j4` failed at `sysproc.c`: including `<sys/wait.h>` introduces musl `kill(pid_t,int)` which conflicts with the kernel's existing `kill(int)` declaration from `proc.h`. Raw logs are `docs/logs/m0-clean-libc.log` and `docs/logs/m0-clean-image.log`; this is a compile failure, no QEMU was run.

After cherry-picking only A2's wait-header fix (`773e79c`, integration cherry-pick `a05d1ce`), a fresh WSL-native build of `libc` and `image` passed. `qtests.py` returned all six official Final markers, with real guest output confirming init/env, `usertests`, `mmaptest`, filesystem commands, device-file I/O and Console recovery. Logs and artifact hashes are in `FINAL-VALIDATION.md` and `docs/logs/m1-*`. This does not close the complete release gates.

### Rules

- Main Agent owns cross-module interfaces, lock order, integration and final release.
- Worktree agents own only their listed source areas and must commit code, tests, evidence and handoff notes.
- No raw disk image is shared between concurrent QEMU runs.
- No user dirty file is reset, stashed destructively, overwritten, or silently included in a release commit.

## Agent assignments

| Agent | Ownership | Worktree | Commit/evidence |
|---|---|---|---|
| A1 VM | D01–03, D15–20, D28 VM; BB1–BB8 | `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-vm` | `4ef3f65`; compile evidence only, runtime NOT RUN |
| A2 Process/Exec | D10, D25–26 process; Exec/Bonus C process control | `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-proc` | active; commit pending |
| A3 FS/FD | D09, D13–14, D21–22, D26, D28 FS; BA1–BA11 | `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-fs` | active; commit pending |
| A4 IPC/Shell | D04–08, D11–12, D22 IPC; Pipe/Console/Poll/tools | `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-ipc` | active; commit pending |
| A5 Verification | D23–24, D27; harness, tests, documents and evidence | `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-verify` | active; commit pending |

### A1 VM worktree handoff

- Branch `final/vm`, final commit `4ef3f65`. Added VM permission/lazy APIs, shared-anonymous backing, dynamic shared-file records, per-process mmap gap allocation, split/merge-safe unmap, mprotect/msync/madvise, page-table pruning and VM/page counters.
- Added `mmaptest` coverage for untouched lazy syscall buffers, cross-page preflight/no illegal partial allocation, private/shared mappings, DONTNEED alias behavior, EOF-tail/full-page faults, middle unmap, guard/NX, VMA hole reuse and 10,000 touched map/unmap cycles. Test source compiled and linked but was not executed.
- Owner compile logs are in the VM worktree (`logs/review-final-compile.log`, `logs/sysvm-final-compile.log`); they are compile-only. Owner full build was blocked by the then-unfixed `sysproc.c` wait-header collision. No VM runtime PASS is claimed.
- A1 requires unified trap dispatch to pass instruction-abort identity while retaining A2 atomic kill/exit-signal logic; Exec must authorize new-stack construction with `ST_BUILD` and set `prot/max_prot` for ELF/stack/guard VMAs.
- D28 truncate/inode invalidation remains open for A3; the VM owner does not claim stale mapping correctness after truncate.

### A2 first delivery (integration review in progress)

A2 commits `773e79c`, `8ea73da`, `4547c40`, `d7b1182`, `d562041` delivered the freestanding wait-option fix, process/wait/kill/nanosleep/proc-info, Exec probes, and full GPR/SIMD/FP context support. Owner logs `proc-validation-summary.log`, `proc-official-qemu.log`, `proc-qtests-markers.log`, and `proctest-qemu.log` record its isolated native build and guest results. Current owner report has explicit open items: lazy Exec argv/envp integration with A1, deterministic guest OOM injection, static ET_EXEC-only format support, and rejection of unsupported signal/rusage behavior. Main review also found x23 lacks a direct contextprobe assertion and production weak no-op stats hooks must be removed before release. A2 is continuing follow-up; this delivery is not yet merged or treated as release PASS.

### M1 official Lab2 baseline failure

The first complete serial `scripts/verify.sh` run in a fresh native-WSL integration snapshot built the kernel, passed Lab1 3/3, then failed Lab2. Reproduction confirmed the same hang. Raw `docs/logs/m1-lab2-gate-run1.log` and `m1-lab2-gate-run2.log` end after `proc 1 exit` and `proc 2 exit`; `proc_test PASS` is absent, with no panic/fail marker. Both runs reached the 300-second gate deadline. Full host context is in `docs/logs/m1-full-verify-console.log`; targeted reproduction output is `m1-lab2-repro-console.log`. A2 and A5 are investigating; G01 remains FAIL until fixed and the whole gate reruns.

### Integration worktree

The clean release integration worktree is `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-integration` on `final-hardening`, created from the tracked M0 documentation baseline and fast-forwarded through M0 docs. It is the eventual G00–G11 release branch; the original main worktree remains untouched with its user dirty files and untracked artifacts.

Each of the five agent Git worktrees is on Windows C:. Agent builds/QEMU must therefore use a uniquely named source snapshot/build/image in WSL-native `/tmp/os-lab-final-{vm,proc,fs,ipc,verify}`; no agent may run QEMU against `/mnt/c` or share a raw image. The source worktree remains authoritative for commits; logs/source changes are copied back after native Linux verification.

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks and field ownership. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

The frozen ABI header has a current AArch64 compile smoke in `docs/logs/m0-os-stats-abi.log`: `os_stats_v1=280` bytes and `os_proc_info_v1=32` bytes under `-Wall -Wextra -Werror`.

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M0 baseline/spec/interfaces | COMPLETE | baseline refs, preserved dirty patch SHA, toolchain, lock-order and syscall ABI contract, original-test comparison, and real compile failure evidence committed |
| M1 root-cause fixes | IN PROGRESS | clean build and base Final QEMU pass after wait-header fix; official Lab2 currently hangs after `proc 2 exit`, open A2/A5 investigation |
| M2 kernel consistency | NOT STARTED | pending |
| M3 Bonus A/B/C | IN PROGRESS | BA2/BA4/BA6/BA8/BA10 current QEMU checks plus BA1/BA3/BA5/BA7/BA9 workspace evidence; remaining items and release rerun pending |
| M4 reliability/performance | NOT STARTED | pending |
| M5 release G00–G11 | NOT STARTED | pending |

### 2026-12-25 — BA3, main workspace (`d300e0d` + local changes)

Implemented regular-file `fsync`/`fdatasync` and shared-page writeback. The first test binary left only 134 free blocks, below the original big-file test requirement. Sharing the failure printer reduced `piotest` from 29,824 to 21,632 bytes, restoring 150 free blocks. The final four-core run checked live mappings across process boundaries, full disk, a failed redo write and two restarts on a private disk. [Evidence and commands](FINAL-BONUS.md) · [serial log](logs/ba3-guest.log) · [host checks](logs/ba3-mock.log).

### 2026-12-25 — BA2, main workspace

Implemented `ftruncate`/`truncate` with inode-level resize, direct/indirect block reclamation, zeroed retained tails, sparse growth, shared-file alias invalidation and explicit errno handling. The same change makes directory cleanup reclaim complete empty trailing blocks while preserving the teaching directory-slot ABI; this closes the repeated-image leak exposed by the new resize test. Added `piotest --truncate`, a `TRUNCATE: OK` qtest marker and repeat-image evidence. Four-core QEMU Final passed, the same image passed two consecutive runs, and host `file_io_test`/`inode_test` passed. [Bonus record](FINAL-BONUS.md) · [QEMU](logs/ba2-guest.log) · [repeat summary](logs/ba2-repeat-summary.log).

### 2026-12-25 — BA8, main workspace

Accepted and retained `O_SYNC`/`O_DSYNC` in open-file status flags; existing per-write log checkpoints already provide the course-device synchronous completion contract. Added `piotest --sync-flags`, qtest marker `SYNC_FLAGS: OK`, and documented that no VirtIO FLUSH feature is negotiated. Current four-core QEMU Final passed all markers including `SYNC_FLAGS: OK`. [Bonus record](FINAL-BONUS.md) · [QEMU](logs/ba8-guest.log) · [gate output](logs/ba8-qtests-output.log).

### 2026-12-25 — BA4, main workspace

Implemented AArch64 `getcwd` by reconstructing directory names from parent directory entries and inode identities. Added nested/root/deleted-cwd, ERANGE and bad-copyout guest coverage through `piotest --cwd`, and registered `GETCWD: OK` in the Final/repeat harness. The test binary stays 29,840 bytes and the clean filesystem image begins at 858/1000 allocated blocks, retaining space for official large-file tests. Four-core QEMU Final passes. [Bonus record](FINAL-BONUS.md) · [QEMU](logs/ba4-guest.log) · [gate output](logs/ba4-qtests-output.log).

### 2026-12-25 — BA6, main workspace

Implemented `renameat` in a focused `sysrename.c` module as one redo-log transaction with sleepable rename serialization, inode-number lock ordering, preflighted target/type/cycle checks, in-place same-directory slot reuse, directory `..`/parent link updates and target link reclamation. The guest regression covers file replacement, cross-directory dirfd, same-inode no-op, missing source, directory movement, parent links, cycle rejection and replacing an empty/nonempty directory. All guest programs compile `-Os` with dead-section elimination so the expanded static `piotest` (33,936 bytes) keeps initial filesystem occupancy at 858/1000 blocks and leaves official `usertests` large-file capacity intact. Four-core Final and two same-image runs passed. Rename WAL crash-cut and worst-case transaction-budget evidence remain open. [Bonus record](FINAL-BONUS.md) · [QEMU](logs/ba6-guest.log) · [repeat summary](logs/ba6-repeat-summary.log).

### 2026-12-25 — BA10 open rollback, main workspace

`openat` now reserves the global file object and per-process descriptor before any create/truncate transaction. Every later failure clears both reservations; `O_TRUNC` no longer changes existing contents before `EMFILE`, and `O_CREAT` cannot leave a path behind when the fd table is full. Added a guest fd-exhaustion/recovery test and `FD_ROLLBACK: OK`; current four-core Final and two same-image repeats pass. The static test binary remains 33,936 bytes and initial image occupancy is 858/1000 blocks. [Bonus record](FINAL-BONUS.md) · [QEMU](logs/ba10-guest.log) · [repeat summary](logs/ba10-repeat-summary.log).
