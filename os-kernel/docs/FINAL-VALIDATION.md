# LabFinal G00–G11 Validation Record

Each release claim below is tied to the exact integration commit and a raw log. Earlier M0/M1 entries remain historical diagnostics and are not used as current release proof.

## Current release evidence

Current integration baseline: `d7ecc53f73c8f9bcb1a98f34b815062ef3e7a93b` (`final-hardening`). The isolated continuation is on branch `final/complete`; current implementation commit is `bf6d31a`. It includes boot-time unknown-syscall ENOSYS checking, non-mutating `pwd`, and checked tool PID/signal narrowing. The shortened release profile on parent `aad717e` stopped before CPU2/CPU4 and 30/10 repeat matrices finished.

The inherited guest release images in the earlier evidence directory were
built at parent commit `1e466a3f802776344fbbcd679d7216613530ae3d`. Those historical
results remain separate from the exact-source evidence below.

- Earlier native-WSL official, process/Exec and extended-image evidence remains historical under `docs/logs/release-20261222T220017Z-1e466a3/` and `docs/logs/final-verify/20261225T144353Z-quick/`; it is not release proof for `eb171b0`.
- The first release profile on `eb171b0` passed official gates, Host Mock, image build, and all current write/rename/namespace WAL cuts, then stopped because its `-O0` performance-baseline guest did not reach the `envcheck` marker. That result is preserved in `docs/logs/final-verify/20261225T234453Z-release/` and is not a completed release result.
- The parent-source run `docs/logs/final-verify/20261226T064246Z-release/` passed delivery audit, upstream/hash checks, harness negatives, image-capacity checks, official build/QEMU, Lab1/2/3 serial gates, the non-pressure Host Mock subset, extended image build, all listed guest WAL matrices, five A/B pairs, and one CPU1 extended run. It was stopped at the user's request while CPU2 run 1 was active. CPU2 completion, CPU4 repeats, and 30/10 image matrices remain incomplete. G10 and pressure were not run. Follow-up `bf6d31a` rebuilds the extended image and passes boot-time ENOSYS, nested `pwd`, the tools family (including integer-overflow argument cases) and `mmaptest` in `docs/logs/final-complete-functional-check.log`.
- The next exact-source attempt `090e139` passed host audit, upstream comparison, harness negatives, official Lab gates, Host Mock, extended image build, and began crash cuts; the initial audit failed only because ANSI color bytes split a retained `23 tests passed` marker. The audit now strips ANSI control sequences before matching markers. A subsequent attempt passed audit and Host Mock but its guest crash driver could not open the just-built extended image; the profile now isolates release images under `build-final-release/` from the official verifier's clean-build path. Both failed attempts' raw logs are retained separately.
- Release-verifier follow-up `02ec85b` contains ANSI normalization and a separate extended-build path. A `b35dc87` release attempt passed audit, official gates, Host Mock, image build and all guest crash cuts, but the CPU/repeat stage then used `build/boot/sd.img` after `verify.sh` had removed that file. Extended/performance builds now use `build-final-release/`; the stress profile is disabled by user request.
- `QTEST_DISABLE_PRESSURE=1` skips the short `pressure-resources-1000` guest family, and the verifier rejects the stress profile. No release command invokes `pressure_qemu.py`. G10 is intentionally NOT RUN at the user's direction; the prior 2-hour summary remains historical.
- Host Mock `inode_write_test` now captures the committed WAL header for a direct-to-indirect four-block write and asserts 7 distinct blocks against `OP_MAX_NUM_BLOCKS=10`; exact-current-source output is preserved at `docs/logs/shared-writeback-budget-host-20261226.log` and the case is part of `verify_all.sh`.

### 2026-12-25 isolated VM integration preflight

- The dirty `main` worktree was left untouched. A clean `final/vm-release` worktree was created at `d7ecc53`. `git diff --name-only e4be379..d7ecc53` contains only `os-kernel/docs/FINAL-VALIDATION.md`; VM guest source is unchanged from the exact `e4be379` logs listed below. Those logs remain inherited evidence, not a fresh d7 runtime run.
- On the d7 candidate, Windows host checks passed: delivery audit (301 required files, 988 scanned text files, 40 executable entry points, zero broken local links), upstream snapshot blob hashes (`snapshot_sha256_ok=1` for all four inputs), and harness positive/negative self-test (`QTEST_HARNESS_SELFTEST: OK`). The upstream comparison still prints expected source differences because the current tree adds extension tests/programs; it is not run with `--check` by the quick profile.
- Native-WSL quick profile passed those host checks and extended CMake configure, then stopped in `extended-libc` with `Wsl/Service/E_UNEXPECTED`. Follow-up `wsl.exe -l -v` reports distro `ext4` `Stopped`; no QEMU was launched for this attempt. This preflight is blocked, not a VM pass. Re-run quick profile and current-head QEMU markers when WSL is operational.
- Recovery: `chkdsk H: /scan` initially reported NTFS issues; after WSL shutdown and scan, a byte-identical VHDX backup was made at `G:\wsl-recovery\ext4-20261225\ext4.vhdx` (SHA-256 `140083F25A05E816B54EE3A441910D26D199987AAAA2584BB66CAF414BBEAADD`). The original `ext4` then booted normally. On the recovered WSL host, exact commit `4f92a54` passed all host stages, extended image build, and four-CPU QEMU: `VM_BONUS: OK`, `EXTENSION_VM: OK`, `EXTENSION_TOOLS: OK`, `EXTENSION_OOM: OK`, `QTEST_EXIT=0`; guest `vm_page_allocation_experiment` reported `reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`. Raw exact-commit evidence is `docs/logs/final-verify/20261225T134734Z-quick/`.
- Exact candidate `a49e258` quick rerun after V2 stats and the msync reboot test: delivery audit, upstream normalized-hash comparison, harness-negative test, image-capacity test, registry validation, extended libc/image build and four-CPU extended QEMU all PASS. `run-01.log` has `QTEST_EXIT=0`, `VM_BONUS: OK`, `EXTENSION_VM: OK`, `EXTENSION_TOOLS: OK`, `EXTENSION_OOM: OK`; guest evidence reports `vm_page_allocation_experiment: OK reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`. The same run prints `MSYNC_REBOOT_STAGE stage=prepare result=PASS`, `MSYNC_REBOOT_STAGE stage=reboot-check result=PASS`, and `MSYNC_REBOOT: OK`. Full logs: `docs/logs/final-verify/20261225T144353Z-quick/`.

### 2026-12-26 committed release candidates `eb171b0` and `1dd94e0`

- The release candidate is committed at `eb171b0e2540bc7adcc8abb8ab2d5ddbff98ce4e`. A watchpoint traced the stale-byte quick failure to a four-kilobyte kernel-stack overrun during `inode_clear`; its native-width 141-entry free-block list crossed into the adjacent shared zero page. The list and `free_many` interface now use the on-disk `u32` block-number width, leaving substantially more kernel-stack headroom.
- The host FS/Mock suite, cache crash cuts (22/22), and the targeted `inode_clear_test` all pass with that narrower free-block list. Precommit extended QEMU quick runs passed at CPUs 1, 2 and 4 after the stack fix; the active release profile is rerunning those gates against the exact commit.
- Current-source namespace crash cuts pass and are archived under `docs/logs/final-verify/eb171b0-namespace/`: create 6 writes/2 home blocks, unlink 8/3, link 6/2, and truncate 6/2; each stayed within the 10-block operation budget, recovered atomic OLD/NEW state, and passed its postcheck.
- `1dd94e0cc850660fbbb5a036801ec39344e9d479` moves VirtIO request `Buf` storage into a bounded static pool instead of placing large request buffers on the 4 KiB kernel stack; the MBR and filesystem paths release those slots after completion. Four-CPU extended QEMU passed after this change.
- Next exact-commit non-pressure command: `bash scripts/verify-final.sh --profile release --runs 30 --reuse-runs 10`. G10 is NOT RUN at user request; record the non-pressure release stages and evidence after completion.
- Performance baseline adjustment: the initial `-O0` kernel A/B image did not reach the guest test prompt and failed the `envcheck` startup gate (the raw first-run logs are retained under `docs/logs/final-verify/20261225T234453Z-release/perf-qemu-ab/`). A separately built `-O1` baseline completed the four-CPU extended qtest matrix with all extension families, process probes and `MSYNC_REBOOT` passing. The release driver now compares that stable `-O1` baseline with the candidate; the optimization level and exact image hashes remain in `perf-qemu-ab/summary.json` after completion.

M0 baseline notes: both the preserved dirty main snapshot (`m0-dirty-build.log`) and the clean integration worktree (`m0-clean-image.log`) currently fail compilation before G00 can start. The first has a missing `shared_page_get` forward declaration; the clean tracked tree has a `kill()` declaration conflict from `<sys/wait.h>`. `m0-clean-libc.log` confirms libc built successfully. These are baseline FAIL/diagnostics, not release-gate results.

M0 interface smoke: `docs/logs/m0-os-stats-abi.log` is a current AArch64 compiler check proving `os_stats_v1` is 280 bytes and `os_proc_info_v1` is 32 bytes with `-Wall -Wextra -Werror`.

M1 baseline after fixing only the kernel/libc wait-header collision: in WSL2 native `/tmp/os-lab-final-integration/os-kernel`, `cmake --build build --target libc -j4`, `cmake --build build --target image -j4`, then `QTEST_GUEST_LOG=docs/logs/m1-final-guest.log python3 docs/tools/qtests.py` all exited 0. Host markers were all present: `USERTESTS: OK`, `MMAPTEST: OK`, `SHELL_IO: OK`, `FILESYSTEM_SMOKE: OK`, `DEVICE_FILE: OK`, `CONSOLE_EOF: OK`. Guest log includes `init: environment verified`, `usertests: all tests succeeded`, both existing mmap COW regressions, `mmaptest: all tests succeeded`, shell file commands and Console EOF recovery. Build/image logs are `m1-libc-build.log` and `m1-image-build.log`. Snapshot was integration commit `a05d1ce7f273b5e790ac7ab530f9dc5a9ceb2bd2`; kernel ELF SHA-256 `ae7baea46d634d65fdad67b635deebf8486b6667fb50fb55844ddac7d94ae35f`; image SHA-256 `6ad2c3f28c07ff3102127a5efaa96a852354143d02d7b3efc8ef87b5c85f44dc`. This is only a baseline gate, not final G00–G11.

First G01 serial attempt and targeted reproduction: Lab1 PASS × 3 (`Usage` 1184/1187/1187); Lab2 FAIL/hang twice. Both guest runs end at `proc 2 exit` without `proc_test PASS`; no panic/failure text was captured. See `m1-lab2-gate-run1.log`, `m1-lab2-gate-run2.log`, `m1-lab2-repro-console.log`, and `m1-full-verify-console.log`. Lab3–Lab6 were not run after fail-fast. Root-cause investigation is active.

A2 owner-only evidence is recorded in its worktree and associates the QEMU image with source commit `d7b1182`: clean build, six official markers, and `proctest`/`execprobe` PASS. It remains an unmerged owner result and does not replace final integrated verification. Current limitations and integration requirements are listed in `FINAL-WORKLOG.md`.

| Gate | Command/profile | Commit | Log | Result |
|---|---|---|---|---|
| G00 | source audit + clean build | exact-source delivery audit and official/extended image builds | `docs/logs/final-verify/20261226T064246Z-release/{delivery-audit,official-image,extended-image}.log` | PASS on `aad717e` |
| G01 | Lab0–Lab6 official serial gates | `lab_gates.py` gates 1/2/3 and Host Mock Lab5/6 subset | `docs/logs/final-verify/20261226T064246Z-release/{lab1-serial,lab2-serial,lab3-serial,host-cache-nonpressure,host-inode-test}.log` | PARTIAL: Lab1/2/3 and non-pressure Lab5/6 cases pass; the parallel cache workloads were intentionally skipped |
| G02 | Final official QEMU suite | `QTEST_EXTENSIONS=0 python3 docs/tools/qtests.py` | `docs/logs/final-verify/20261226T064246Z-release/official-{qemu,guest}.log` | PASS on `aad717e` |
| G03 | D01–D28 + extension matrix | registered extended `qtests.py` families | `docs/logs/final-verify/20261226T064246Z-release/qemu-runs-1-cpu1-persistent0/` | PARTIAL: exact-source CPU1 registered suite passes once; CPU2 run was interrupted and CPU4 repeat was not run; broader D/Bonus matrix remains open |
| G04 | BA/BB/BC QEMU suites | extended registered FS/VM/stats/tools families | exact-source CPU1 run plus WAL and Host Mock evidence under `docs/logs/final-verify/20261226T064246Z-release/` | PARTIAL: registered CPU1 suite and targeted WAL/writeback checks pass; full Bonus rubric/error matrix remains open |
| G05 | fault injection/resource/concurrency | Host Mock and guest OOM/error/resource recovery | `docs/logs/final-verify/20261226T064246Z-release/host-*.log` and CPU1 guest run | PARTIAL: non-pressure Host Mock, selected OOM/ENOSPC, and recovery tests pass; parallel cache and broader failure matrix were not run |
| G06 | crash/recovery independent images | host cuts plus guest raw-image WAL cuts | `docs/logs/final-verify/20261226T064246Z-release/guest*-crash-cuts/` | PASS for the covered matrix: write 10; rename 10/4 home blocks; file replacement 8/3; indirect-boundary 14/6; empty-directory overwrite 12/5; namespace create/unlink/link/truncate 6/8/6/6 writes and 2/3/2/2 home blocks. All satisfy the 10-block budget |
| G07 | 1/2/4 CPU profiles | exact extended qtests at CPU 1/2/4 | `docs/logs/final-verify/20261226T064246Z-release/qemu-runs-1-cpu1-persistent0/`; CPU2 partial log beside it | PARTIAL: CPU1 passes once; CPU2 run 1 interrupted; CPU4 extended repeat not run |
| G08 | 30 Final + 10 image reuse | repeat driver and persistent stats stability | `docs/logs/final-verify/20261226T064246Z-release/run-outcome.txt` | NOT RUN: only one independent CPU1 run completed; 30/10 matrix not run |
| G09 | performance A/B | five alternating baseline/candidate QEMU pairs | `docs/logs/final-verify/20261226T064246Z-release/perf-qemu-ab/summary.json` | PASS: five pairs completed |
| G10 | mixed guest pressure | `scripts/pressure_qemu.py --seconds 7200` | disabled per user request | NOT RUN by request; pressure process not launched; historical summary is not substituted |
| G11 | fresh clone/release artifact/PDF | real local clone, full build and official regression | `docs/24300240055-final.pdf`; SHA-256 `7df182583c333ad085dc90e4081adc01a40cdad384d2f0892cdd7f9c46dedb3b` | PARTIAL: final PDF is regenerated and hash-bound; fresh-clone build was not run |

## M0 baseline distinction

- The isolated clean tree at `c977f51` built under WSL-native `/tmp` and failed
  compiling `src/kernel/sysproc.c`: the kernel's `kill(int)` conflicts with
  musl's `kill(pid_t, int)` declaration. Exit status was 1, and
  `/tmp/oslab-baseline-c977f51/build/boot/sd.img` did not exist.
- The separate dirty-snapshot diagnostic supplied by the main agent fails in
  `paging.c` due to a missing `shared_page_get` forward declaration. This is a
  separate diagnostic; it is not conflated with the clean baseline failure.
- No A5 extension Final QEMU test has been run. The M1 Lab2 gate was run on a
  fresh private image from a copied integration source in native WSL. Native
  A5 profile scripts use a unique `/tmp/os-lab-final-verify/<run-id>`
  source/build/image location and copy logs only back to the Windows worktree.
- AArch64 layout assertions are executable in the new guest test source:
  `sizeof(os_stats_v1)==280`, `sizeof(os_proc_info_v1)==32`, and key field
  offsets. The AArch64 `finaltests` executable compiled successfully in the
  WSL-native quick profile; the in-guest runtime check still requires QEMU.
- M1 Lab2 was independently rebuilt from the retained integration source and
  rerun with a separate WSL-native image. It stalled after two child exit
  markers until the 300-second deadline; see `FINAL-M1-LAB2-REPRO.md`. The
  historical successful Lab2 log is a comparison only and does not change this
  current FAIL.
- On the exact current A5 snapshot, the host Mock configure/build/cache/inode/
  crash tests all returned 0. `cache_test` reports 23/23, `inode_test` prints
  its eight named pass cases, and `cache_crash_test` reports recovered for all
  22 write cuts. This is host Mock evidence only, not QEMU/guest evidence.
- The latest quick profile itself returned BLOCKED (exit 2) after the extended
  image build failed at `sysproc.c`. Its temporary source snapshot was
  `ea05246eee0f1bf708ec24d32eb262141dc85ab3`, based on worktree HEAD
  `57ba570582a0c4364dcc80e1c86ca86a0ad4ca9b`; no QEMU command was launched.
- The current verifier source also built `finaltests` for AArch64 successfully
  as an isolated target. Audit, upstream hashes, harness negative cases,
  capacity cases, CMake configuration and libc build passed in that run.
- A fresh native WSL clone/checkout of `final/verify` at commit
  `7a35a0800165fc15514c2d3cec7b66cde4e8e281` passed delivery audit (300
  required files, 40 executable entry points), upstream comparison, all
  harness negatives, image capacity tests and saved Mock evidence validation.
  The clone did not launch QEMU; fresh full-build/release checks remain
  blocked by the kernel `sysproc.c` conflict.
- The default official image remains 1000 blocks and excludes `finaltests`.
  `OS_LAB_EXTENDED_IMAGE=ON` opts into the 4096-block image. `mkfs` emits
  per-binary and total required/available block counts and rejects overflow.
  Official-fit, official-overflow, per-file-limit and extension-fit cases
  passed in WSL; actual A5 bundle capacity was also measured and logged below.
- The exact A5 user binary list, explicitly including the 54,880-byte
  `finaltests`, was passed to host mkfs in WSL. Its current A5 snapshot totals
  771 required data/indirect/root blocks out of 908 (137 free) at the official
  limit and 771 out of 4004 (3233 free) at the extended limit; both host mkfs
  runs returned 0. This bundle predates the A1 `mmaptest` additions and does
  not replace the main integration owner's separate 858/908 estimate. The
  preflight runs on the final integrated list at every image generation.
