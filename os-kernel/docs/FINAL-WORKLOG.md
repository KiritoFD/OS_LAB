# LabFinal G00–G11 Worklog

> 2026-12-26 · 当前开发与交付分支为 `main`。[交付计划](FINAL-PLAN.md)和[验证记录](FINAL-VALIDATION.md)列出本轮实现与实测范围。以下阶段记录保留当时的提交、路径与测试口径。

## 2026-12-26 · main 收尾

清理与计划 `011a79e` → 目录锁、截断和缓存回收 `fe940e9` → 同步位与镜像身份 `2deb4df` → 重启和缺失命令检查 `2e99652` → VirtIO 完成通知、内嵌等待节点与空闲调度 `ee2c6ec`。

[本轮原始记录](logs/final-main/ee2c6ec/) · [历史故障现场](logs/final-main/diagnostics/) · [结果与限制](FINAL-VALIDATION.md)

## Shortened release candidate — `aad717e`

### Focused follow-up — `bf6d31a`

- The unknown-syscall assertion now runs in startup `envcheck` and is a required
  QEMU bootstrap marker. This preserves the `finaltests` binary below the
  teaching filesystem's 140-block per-file limit.
- `kill` tools reject PID/signal values outside the kernel's signed integer
  ABI before casting. Current extended image build and private-image guest run
  pass `envcheck`, the tools family and `mmaptest`; the log is
  `docs/logs/final-complete-functional-check.log`.
- Host delivery audit and the QEMU harness positive/negative/registry
  self-test pass. Long release matrices and pressure remain unrun as recorded
  in the validation table.

### Follow-up implementation — `90946b4`

- Unknown syscall dispatch now returns `-ENOSYS` instead of `-1`/`EPERM`.
- The focused ABI proof was moved into the startup `envcheck` path so it does
  not grow `finaltests` past the course per-file block limit. The harness
  requires `envcheck: unknown syscall ENOSYS verified` at boot.
- Tool `kill` now rejects PID/signal values that overflow `pid_t`/`int` before
  narrowing, preventing a large argument from turning into a different valid
  kill request.
- This is a focused correctness follow-up, not a rerun of the stopped
  release-scale matrices recorded below. Pressure and G10 remain NOT RUN.

### Tool/VM focused follow-up — `148852d` / `bf6d31a`

- Replaced the `pwd` alias's upward `chdir` walk with `getcwd`, so it no longer
  mutates the tool process's current directory. Removed the unused inode-format
  include from the shared tools source.
- Rebuilt the extended tools/image targets. A private-image QEMU check ran
  `mkdir pwd-check; cd pwd-check; pwd` and observed `/pwd-check`, then ran the
  registered `tools-commands` family and full `mmaptest`; both passed. Raw
  output is `docs/logs/final-complete-functional-check.log`.
- This focused run did not start pressure or the long release matrices.

### Bonus A focused continuation — 5a941b0

- Extended image now installs `piotest` and `dirtest`, and the QEMU extension
  runner invokes them after the registered families.
- Fixed `getdents64` zero-size/unaligned/deleted-directory behavior, directory
  `d_type` reporting without recursive `.` locking, cursor preservation after a
  short record, directory `pread`/`ftruncate` errno, `linkat` directory errno,
  path `ENAMETOOLONG`, `O_SYNC` preservation under `F_SETFL`, and shared-file
  truncate alias retention/zeroing.
- Focused guest output passes BA1/BA2/BA4/BA5/BA6/BA7/BA8/BA9/BA10 markers in
  `docs/logs/bonus-a-guest-tests.log`. The long release and pressure matrices
  remain intentionally unrun.
- Follow-up review found that the `pwd` alias walked to the root by changing
  its own cwd. It now calls `getcwd` directly. The extended image and `pwd`
  targets rebuilt; a private QEMU image verified `/pwd-check`, and the ABI
  family (including `ENOSYS`) passed. Output is
  `docs/logs/final-complete-targeted-guest.log`.

- The latest exact source is `aad717eff00d4b7293b0aae3277cc68ee52ddf88`.
  It includes kernel/guest source `1dd94e0`, rename boundary crash cases,
  pressure-safe Host Mock selection, release build isolation, and the
  shared-writeback budget regression.
- Rebuilt Host Mock targets `cache_test`, `inode_test`, `cache_crash_test`,
  `inode_clear_test`, `file_io_test`, `file_table_test` and `file_table_bench`
  successfully after that fix.
- Commit `1dd94e0cc850660fbbb5a036801ec39344e9d479` includes shared VM/FS
  synchronization, precise path errors, a stable `-O1` performance baseline,
  the on-disk `u32` inode block list, and a bounded static pool for VirtIO
  request buffers so deep I/O paths do not consume large kernel-stack frames.
- Native-WSL Host FS/Mock tests, 22/22 host cache crash cuts, targeted
  `inode_clear_test`, and four-CPU extended QEMU pass after these changes. One
  alternating `-O1` baseline/candidate performance pair passed.
- The prior `eb171b0` release attempt passed through all guest WAL-cut stages
  but stopped at an `-O0` performance-baseline startup failure. Its logs are
  preserved under `docs/logs/final-verify/20261225T234453Z-release/`.
- The namespace crash-cut runs from `eb171b0` passed create/unlink/link/
  truncate at 6/8/6/6 WAL writes and 2/3/2/2 distinct home blocks. Raw logs and
  budget summaries are under `docs/logs/final-verify/eb171b0-namespace/`.
- The direct-to-indirect Host Mock regression measures the committed WAL header,
  observing 7 distinct home blocks for four data blocks (data + indirect +
  bitmap + inode-table), with `OP_MAX_NUM_BLOCKS=10`. Its current working-tree
  output is archived in `docs/logs/shared-writeback-budget-host-20261226.log`.
- The exact-source release run at `docs/logs/final-verify/20261226T064246Z-release/`
  was stopped at the user's request to reduce test time. Official QEMU, Lab1–3,
  Host Mock non-pressure subset, all nine WAL-cut suites, five A/B pairs and one
  CPU1 extended run passed. CPU2 was interrupted; CPU4 and 30/10 repeat matrices
  were not run. G10 and pressure remain NOT RUN.
- Release-verifier commit `02ec85b6bde27c65ccf192088e78b6f90f07790c`
  normalizes ANSI escape sequences before checking retained test markers and
  places extended/performance builds under `build-final-release/`, outside the
  official verifier's clean-build directory. The exact release rerun is pending.
- Release profile on `1dd94e0` stopped at the Host Mock build because the
  shared `virtio_blk_rw` stub collided with `file_io_test`'s strong test stub.
  The Host Mock stub is now weak; the official Host FS/Mock targets including
  `file_io_test` rebuild successfully. Exact release rerun is pending.
- A later `090e139` release attempt exposed a stale colored Lab5 marker in the
  audit; after ANSI normalization it passed the audit. Another `090e139` attempt
  passed official gates and Host Mock but failed opening the extended image at
  the first crash-cut stage. `02ec85b` contains fixes for both verifier issues;
  the exact current-source release profile remains pending.
- A subsequent `b35dc87` attempt passed the audit, official gates, Host Mock,
  extended image and all base/rename/namespace crash cuts. The CPU/repeat stage
  then found that `verify.sh` removes the old `build/` directory; extended,
  performance and crash-cut stages now use `build-final-release/` to avoid that collision.
- Pressure execution, including the short pressure family and long G10 driver,
  is disabled per user request. The verifier rejects the `stress` profile.

### Exact-source non-pressure run `aad717e` — 2026-12-26

- Completed stages: delivery audit, upstream comparison, harness negative tests,
  image capacity, official image/QEMU, Lab1/2/3 serial gates, non-pressure Host
  Mock subset, extended image, guest WAL cuts, five A/B pairs and one CPU1 run.
- Host evidence: cache 14/14 non-pressure, inode 8/8, cache crash 22/22,
  inode clear, file I/O and shared-writeback budget (7 distinct blocks / 10).
- Guest crash evidence: base write 10 cuts; rename 10/4 blocks; rename-file
  8/3; rename-indirect 14/6; rename-empty 12/5; namespace create/unlink/link/
  truncate 6/8/6/6 writes and 2/3/2/2 blocks. All recovered atomically and fit
  the transaction budget.
- Stopped during CPU2 repeat run 1 at user request. CPU2 did not complete;
  CPU4 repeat and 30/10 independent/persistent matrices were not run. This is a
  partial release result, not an all-gates pass.

## BA6 rename crash-cut evidence — December 26, 2026

- Candidate commit `5bffd4d4f536547d129e3934f999c92aa34c74ca` adds a private-image guest crash driver for two cross-directory rename shapes. The exact source hashes and build/run logs are in `docs/logs/ba6-rename-crash-20261226-final/`.
- Directory move reached all 10 WAL writes over four distinct home blocks; regular-file replacement with a retained old-target hard link reached all 8 writes over three distinct home blocks. Every cut recovered the complete OLD state before log-header publication or NEW state after publication, then accepted a post-recovery write and verified it after a third boot.
- The driver also re-ran the existing writeback WAL cuts (10/10). Static source accounting bounds the rename transaction at seven distinct home blocks under `OP_MAX_NUM_BLOCKS=10`; that bound is not a guest test at the indirect-directory or empty-directory-overwrite boundaries.
- G06 and BA6 remain partial: create/truncate/link/unlink crash matrices and the remaining rename boundary/error cases are still open. Evidence covers the course redo-log/block-device model, not hardware power-loss behavior.
- The final PDF was regenerated after the follow-up implementation and
  validation status were recorded. SHA-256:
  `7df182583c333ad085dc90e4081adc01a40cdad384d2f0892cdd7f9c46dedb3b`.

## Exact release verification — December 24, 2026

- The short exact-head matrix reached commit `3b869f1`: official QEMU,
  CPU1/2/4 extension profiles, `PROCTEST`, deterministic OOM cases, IPC, and
  the exact Lab1–Lab3 serial gates pass. Host FS/UBSan evidence at
  `host-3b869f1-20261224T053827Z/` includes cache crash recovery 22/22.
- Guest crash-cut evidence at
  `g06-3b869f1-20261224T051008Z/cuts/summary.json` covers ten completed WAL
  write boundaries. Each same-image reboot recovered an all-old or all-new
  file, then passed a third-boot post-recovery check. This is explicitly the
  course block-device model, not hardware power-loss durability.
- The exact business-tree repeat at `3b869f1` passed 30/30 independent images
  and 10/10 persistent images. Every persistent run had identical per-family
  inode/block snapshots (`persistent_stats_consistent=1`). The earlier
  `PANIC0` was traced to the rmdir leak and fixed by `7827086`; orphan-dirfd/
  cwd hardening followed in `e0987e1`.
- G09 now has a real-QEMU A/B driver that records disk cycles, family timings,
  image hashes and raw logs. Five alternating pairs completed against
  `bc87998`; G10 retained raw logs and G11 PDF binding remain open.

## Persistent-image resource regression — Dec 24, 2026

- Exact commit `bc87998` passed the independent-image 30-run extension matrix
  (30/30), but persistent reuse failed in runs 2, 4, 6, 8, 9 and 10. Per-family
  `df` snapshots showed free inode/block counts falling between boots; later
  runs hit `PANIC0` or `ENOSPC`. The failure was preserved under
  `docs/logs/repeat-bc87998-20261223T190528Z/`.
- Root cause: `unlinkat(..., AT_REMOVEDIR)` reduced a directory's initial link
  count of two to one. `inode_put()` therefore retained the unreachable
  directory inode and data block. Commit `7827086` sets the removed directory's
  link count to zero and adds a guest `fstatfs` assertion that rmdir restores
  both free-inode and free-block counts.
- Follow-up review found that a still-open dirfd or cwd could be used to create
  entries beneath the now-unlinked directory. Commit `e0987e1` rejects path
  traversal and insertion through zero-link directories and adds dirfd/cwd,
  `linkat`, and `renameat` recovery regressions. Its clean image is built; the
  new guest regression and repeat gates are pending exact-head QEMU execution.

## Release integration update — commit `dcd3094`

- A1 VM, A2 Process/Exec, A3 FS/FD, A4 IPC/Shell and A5 verification changes
  are integrated on `final-hardening` at `dcd3094be4b622d9d1ad2b469e09ab05d0bcb426`.
- The exact native-WSL release run built separate official and extended images.
  Official QEMU passed all base Final markers. Extended QEMU passed all base
  markers plus ABI, FD, path, positional-I/O, pipe, VM, process, Exec, course,
  FS, poll and tool-alias families; pressure families are retained in source
  only and excluded from active verification by user direction.
- The independent process/Exec runner passed and Lab2 passed 20/20 on the same
  release source. Raw evidence is under
  `docs/logs/release-20261222T220017Z-1e466a3/`.
- The current release evidence does not close G03's complete D01–D28 matrix or
  G05–G11 release-scale requirements. Those remain explicitly pending until
  their own current commands and logs exist.

## M0 — baseline and ownership

### A5 verification activity (isolated branch `final/verify`)

- Branch was created before the first A5 commit. Baseline/audit commit:
  `00fb8e1`; M0 clean-build capture: `6e9b8f8`.
- Cherry-picked ABI commit `c488eb8` as `f8d63d4` and lock-order contract
  `6798f9f` as `57ba570`; `.agent_goal.md` conflict was resolved by retaining
  the existing A5 status and adding only the ABI line.
- M0 clean source was copied to WSL-native `/tmp/oslab-baseline-c977f51` and
  built. It failed at `sysproc.c` with the musl/kernel `kill` declaration
  conflict. The separate dirty-snapshot `paging.c` missing declaration is
  preserved as a supplied main-worktree diagnostic, not claimed as reproduced
  on the clean source.
- Verification driver now allocates a unique WSL-native source/build/image
  tree under `/tmp/os-lab-final-verify/<run-id>`; source and evidence are
  copied from there only after the run. No Windows-drive build/QEMU is used.
- Quick profile at source snapshot `a4b4dd9` (base commit
  `57ba570582a0c4364dcc80e1c86ca86a0ad4ca9b`) passed delivery audit, frozen
  upstream hash check, harness-negative checks, registry JSON validation,
  configure, libc build, and AArch64 `finaltests` build. Full image build
  failed at the same `sysproc.c` prototype conflict. QEMU was not launched.
- Frozen ABI assertions compile in `finaltests`: stats size 280 bytes,
  process-info size 32 bytes, and selected field offsets. Guest execution is
  still blocked.
- The usertest hunk from the saved dirty patch was separated into new Pipe
  cases. Official `usertests`/`mmaptest` are untouched by A5; the upstream
  blobs, hashes and diff command are under `docs/tools/upstream/`. The
  `vm_bonus_test: OK` marker is mandatory in qtests/repeat logs and remains
  unobserved until an image can boot.
- Image-space handling is verification-only and opt-in: default build omits
  `finaltests` from the original 1000-block image; `OS_LAB_EXTENDED_IMAGE=ON`
  builds a separate 4096-block image. The host `mkfs` preflight checks every
  binary and the test suite covers official fit/overflow, per-file maximum and
  extended fit. A4/main should preserve the conditional image contract.
- Remaining blocked items: kernel process compile fix (owner), full VM bonus
  integration marker, guest fault-injection hooks, guest crash cuts,
  `os_stats`/`os_proc_info` implementation tests, QEMU performance A/B and
  all real guest/long-pressure tests; active pressure execution is prohibited
  by the user and has been removed from the plan.
- M1 Lab2 rerun completed against a fresh copy of the retained original
  integration source and a new image: QEMU remained alive, produced no serial
  progress for 300.096 s after `proc 2 exit`, and did not print `proc_test PASS`.
  Raw bytes and exact driver timing are in `FINAL-M1-LAB2-REPRO.md`. The
  separate attempt against newer main HEAD `7ba58fd` failed before QEMU in
  `paging.c` (`shared_page_get` declaration); it is not the M1 gate result.
- Latest WSL-native current-source checks passed the delivery audit, frozen
  upstream comparison, negative harness self-tests, mkfs capacity tests,
  CMake configure, libc build, and extended-image `finaltests` AArch64 compile.
  The exact current source still cannot complete an image build because of
  owner-side kernel compile failures; no extension QEMU was started.
- Host Mock run at `/tmp/os-lab-final-verify/host-mock-1797965653` completed
  with configure/build/cache/inode/crash exits all 0: cache 23/23, inode 8/8,
  and crash-cut recovery 22/22. Full output and SHA-256 hashes were copied to
  `docs/logs/final-verify/host-mock-base/`; this is not guest evidence.
- The latest end-to-end quick profile at snapshot `ea05246` again passed
  delivery audit, upstream comparison, all negative protocol tests, image
  capacity tests, JSON registry, CMake configure and libc. It failed at the
  same `sysproc.c` musl/kernel `kill` prototype conflict and recorded
  `QEMU_STARTED=0`. Raw logs are under
  `docs/logs/final-verify/20261222T190916Z-quick/`.
- A native WSL fresh clone/checkout at final A5 commit
  `7a35a0800165fc15514c2d3cec7b66cde4e8e281` passed the audit, upstream,
  negative harness, image capacity and host Mock evidence checks. QEMU remained
  unstarted because no image was built; exact output is in
  `docs/logs/final-verify/fresh-clone-host.log`.
- WSL host mkfs was also run on the actual A5 registered binary bundle including
  `finaltests`: 771/908 data blocks required for the official size and 771/4004
  for extended. Both host-generated filesystem images succeeded. The separate
  owner-reported 858/908 figure applies to its later user binary set; the
  runtime preflight will calculate that exact integrated set.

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
| A1 VM | D01–03, D15–20, D28 VM; BB1–BB8 | `final/vm` | `13939df` integrated; `section_fork_test` added to current mmaptest |
| A2 Process/Exec | D10, D25–26 process; Exec/Bonus C process control | `final/proc` | `d54336d` merged; owner evidence in `docs/logs/proc-final-validation.log` |
| A3 FS/FD | D09, D13–14, D21–22, D26, D28 FS; BA1–BA11 | `final/fs` | `0a4e839` already in main history |
| A4 IPC/Shell | D04–08, D11–12, D22 IPC; Pipe/Console/Poll/tools | `final/ipc` | `06bfdfc` merged; current IPC/console markers pass in `final-merge-vm-qtests.log` |
| A5 Verification | D23–24, D27; harness, tests, documents and evidence | `final/verify` | `ded649f` merged; current verifier/tools retained |

### A2 integrated Process/Exec delivery

A2 commits `773e79c`, `8ea73da`, `4547c40`, `d7b1182`, `d562041` and follow-ups through `c02eeb6` delivered process/wait/kill/nanosleep/proc-info, Exec probes, and GPR/SIMD/FP context support. The branch was integrated by `d54336d`; owner build and guest evidence remains under `docs/logs/proc-*`. Scope limits include static `ET_EXEC` only, no full POSIX signal handlers/process groups, rejected non-null `wait4` rusage, and no deterministic guest allocator-exhaustion test. These owner results do not claim every release gate is closed.

### A1 integration build

The A1 merge snapshot in `final-hardening` was copied to fresh WSL-native `/tmp/os-lab-final-mergevm/os-kernel`, with generated build artifacts excluded and `build/` removed. `cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0`, `cmake --build build --target libc -j4`, and `cmake --build build --target image -j4` all passed. Logs are currently in the isolated snapshot (`docs/logs/mergevm-libc.log`, `mergevm-image.log`); real QEMU Final/VM validation is running separately.

### A1 VM worktree handoff (owner review)

- Branch `final/vm`, final commit `4ef3f65`. Added VM permission/lazy APIs, shared-anonymous backing, dynamic shared-file records, per-process mmap gap allocation, split/merge-safe unmap, mprotect/msync/madvise, page-table pruning and VM/page counters.
- Added `mmaptest` coverage for untouched lazy syscall buffers, cross-page preflight/no illegal partial allocation, private/shared mappings, DONTNEED alias behavior, EOF-tail/full-page faults, middle unmap, guard/NX, VMA hole reuse and 10,000 touched map/unmap cycles. Test source compiled and linked but was not executed.
- Owner compile logs are in the VM worktree (`logs/review-final-compile.log`, `logs/sysvm-final-compile.log`); they are compile-only. Owner full build was blocked by the then-unfixed `sysproc.c` wait-header collision. No VM runtime PASS is claimed.
- A1 requires unified trap dispatch to pass instruction-abort identity while retaining A2 atomic kill/exit-signal logic; Exec must authorize new-stack construction with `ST_BUILD` and set `prot/max_prot` for ELF/stack/guard VMAs.
- D28 truncate/inode invalidation remains open for A3; stale mapping correctness after truncate is not claimed.

### VM section-fork regression integration

- Integrated `section_fork_test` from `final/vm` into the current `mmaptest`, retaining the newer VM bonus and msync-reboot coverage.
- The underlying sentinel bug is already fixed by the `_for_in_list` termination change from `d7b1182`. The additional per-loop sentinel skips in `13939df` are redundant with that macro and were not carried into the current implementation.
- Branch evidence under `logs/m1-sentinel-qtests-{guest,host}.log` reaches `section_fork_test: OK`, then stops at `Unknown syscall 501` in that older staged snapshot. This is regression evidence only, not a full-suite pass for the integrated head.
- The current merged source was rebuilt in a clean WSL-native snapshot and passed `qtests.py` at CPU1 with extensions and pressure disabled: official usertests, mmap/VM bonus (including `section_fork_test` and whole-page truncate faults), shell/filesystem/device/console tests, and the msync reboot check. Evidence: `docs/logs/final-merge-vm-{image-build,guest,qtests,hashes}.log`.
- Integration fixes found by that run: removed the undefined `init_space_accounting()` call (block/inode accounting initializes in their owning layers), set read/execute permissions on the bootstrap icode section, matched the nonblocking-pipe test buffer to its 4096-byte capacity, preserved `O_SYNC` in `F_SETFL`, and revoked resident shared aliases wholly beyond a shrunken file's EOF.
- This was a single CPU1 functional run; pressure, G10, and long repeat matrices remain NOT RUN.

### A5 verification history integration

- Merged the `final/verify` commit history after comparing its tree with current main. It has no branch-only paths; current main already contains the verifier artifacts with newer release, msync-reboot, and extension handling. The older branch snapshots were not used to replace them. The release verifier rejects stress, and G10 remains NOT RUN.

### M1 official Lab2 baseline failure

The first complete serial `scripts/verify.sh` run in a fresh native-WSL integration snapshot built the kernel, passed Lab1 3/3, then failed Lab2. Reproduction confirmed the same hang. Raw `docs/logs/m1-lab2-gate-run1.log` and `m1-lab2-gate-run2.log` end after `proc 1 exit` and `proc 2 exit`; `proc_test PASS` is absent, with no panic/fail marker. Both runs reached the 300-second gate deadline. Full host context is in `docs/logs/m1-full-verify-console.log`; targeted reproduction output is `m1-lab2-repro-console.log`. A2 and A5 are investigating; G01 remains FAIL until fixed and the whole gate reruns.

### Integration worktree

The clean release integration worktree is `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-integration` on `final-hardening`, created from the tracked M0 documentation baseline and fast-forwarded through M0 docs. It is the eventual G00–G11 release branch; the original main worktree remains untouched with its user dirty files and untracked artifacts.

Each of the five agent Git worktrees is on Windows C:. Agent builds/QEMU must therefore use a uniquely named source snapshot/build/image in WSL-native `/tmp/os-lab-final-{vm,proc,fs,ipc,verify}`; no agent may run QEMU against `/mnt/c` or share a raw image. The source worktree remains authoritative for commits; logs/source changes are copied back after native Linux verification.

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks and field ownership. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

The frozen ABI header has a current AArch64 compile smoke in `docs/logs/m0-os-stats-abi.log`: `os_stats_v1=280` bytes and `os_proc_info_v1=32` bytes under `-Wall -Wextra -Werror`.

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

### Cross-agent interface freeze

Bonus C syscall ownership is fixed: standard AArch64 numbers 173/129/101 for `getppid`/`kill`/`nanosleep`; custom 501 `os_stats(version,out,size)` and 502 `os_proc_info(pid,out)`. A1/A2/A3/A4 fill the shared versioned `os_stats_v1` using module hooks. A2 implements process info from a protected scalar snapshot and copies to userspace only after dropping scheduler locks. See `FINAL-INTERFACES.md`.

## Milestones

| Milestone | Status | Evidence |
|---|---|---|
| M0 baseline/spec/interfaces | COMPLETE | baseline refs, preserved dirty patch SHA, toolchain, lock-order and syscall ABI contract, original-test comparison, and real compile failure evidence committed |
| M1 root-cause fixes | COMPLETE | exact release source passes official Final, extended Final, process/Exec probes and Lab2 20/20 |
| M2 kernel consistency | COMPLETE for registered matrix | VM/FS/FD/IPC/process integration and current extension suite pass; full D matrix remains open |
| M3 Bonus A/B/C | IN PROGRESS | registered BA/BB/BC guest families pass; full rubric evidence matrix remains open |
| M4 reliability/performance | IN PROGRESS | host/guest pressure evidence exists; fault injection, crash cuts, A/B and long pressure remain |
| M5 release G00–G11 | IN PROGRESS | exact release builds and G02 pass; serial Lab gates and G03/G05–G11 remain |

## Isolated VM/BB7/BB2 candidate — Dec 25, 2026

- The clean `final/vm-release` worktree is based on `d7ecc53`; source-equivalent
  VM guest runtime proof existed at `e4be379`. Main `d300e0d` remained dirty and
  was not merged or overwritten.
- Commit `4f92a54` adds `os_stats_v2` while preserving the 280-byte V1 prefix.
  `physical_page_allocations` counts successful physical frame allocations,
  including frame reuse. The registered guest experiment reserves 64 MiB,
  touches three sparse pages, forks and triggers COW; measured deltas are 0
  allocations for untouched reserve, 4 for sparse touches, and 13 for the
  fork/COW workload. Exact candidate evidence is at
  `docs/logs/final-verify/20261225T144353Z-quick/`.
- Commit `a49e258` adds `MSYNC_REBOOT`: a private image is prepared by a guest
  that calls `msync(MS_SYNC)` then blocks; host termination happens before
  `munmap`/exit; the same image is rebooted and the persisted bytes are read
  and checked. Exact candidate `a49e258` passed the entire quick host/extended
  build/four-CPU QEMU sequence; both msync stages and the aggregate marker pass
  in `docs/logs/final-verify/20261225T144353Z-quick/`.
- BB remains `PARTIAL`: the worst-case shared writeback distinct-block budget,
  broader rubric cases, and release-scale verification remain open. `MSYNC`
  now has reboot persistence evidence but no physical hardware cache-flush
  guarantee is claimed.
