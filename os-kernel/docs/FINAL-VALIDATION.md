# LabFinal G00–G11 Validation Record

Each release claim below is tied to the exact integration commit and a raw log. Earlier M0/M1 entries remain historical diagnostics and are not used as current release proof.

## Current release evidence

Current integration baseline: `d7ecc53f73c8f9bcb1a98f34b815062ef3e7a93b` (`final-hardening`). The isolated release candidate is on branch `final/vm-release`; current release source is `b35dc879cf8aece3489691bccb6f7b21616f8d86` (kernel/guest changes from `1dd94e0`, Host Mock/verifier fixes, and shared-writeback budget regression).

The inherited guest release images in the earlier evidence directory were
built at parent commit `1e466a3f802776344fbbcd679d7216613530ae3d`. Those historical
results are retained for diagnosis and comparison; they are not the current
release-source G00–G11 result. The exact current-source run is recorded separately
under its own SHA/date directory when complete.

- Earlier native-WSL official, process/Exec and extended-image evidence remains historical under `docs/logs/release-20261222T220017Z-1e466a3/` and `docs/logs/final-verify/20261225T144353Z-quick/`; it is not release proof for `eb171b0`.
- The first release profile on `eb171b0` passed official gates, Host Mock, image build, and all current write/rename/namespace WAL cuts, then stopped because its `-O0` performance-baseline guest did not reach the `envcheck` marker. That result is preserved in `docs/logs/final-verify/20261225T234453Z-release/` and is not a completed release result.
- The verifier now builds a stable `-O1` baseline. It completed the 4-CPU extended qtest suite including process/Exec probes and `MSYNC_REBOOT`; one alternating baseline/candidate QEMU pair also passed. The exact-source `b35dc87` release profile is pending and will rerun official gates, Host Mock, all WAL cuts, CPU 1/2/4, five A/B pairs, 30/10 image matrices, and 7200-second mixed pressure.
- The next exact-source attempt `090e139` passed host audit, upstream comparison, harness negatives, official Lab gates, Host Mock, extended image build, and began crash cuts; the initial audit failed only because ANSI color bytes split a retained `23 tests passed` marker. The audit now strips ANSI control sequences before matching markers. A subsequent attempt passed audit and Host Mock but its guest crash driver could not open the just-built extended image; the profile now isolates release images under `build-final-release/` from the official verifier's clean-build path. Both failed attempts' raw logs are retained separately.
- Release-verifier follow-up `02ec85b` contains ANSI normalization and a separate extended-build path. A `b35dc87` release attempt passed audit, official gates, Host Mock, image build and all guest crash cuts, but the CPU/repeat stage then used `build/boot/sd.img` after `verify.sh` had removed that file. Extended/perf/stress build paths now use `build-final-release/`; another exact-source run is pending.
- The G10 pressure driver is included in the same full profile with a 7200-second default and progress/status records every ten rounds. Do not substitute the older 2-hour summary for this exact-source run.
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
- Next exact-commit command: `bash scripts/verify-final.sh --profile release --runs 30 --reuse-runs 10 --duration-seconds 7200`. Its G00–G11 result is pending; record its evidence directory and per-stage outcome after completion.
- Performance baseline adjustment: the initial `-O0` kernel A/B image did not reach the guest test prompt and failed the `envcheck` startup gate (the raw first-run logs are retained under `docs/logs/final-verify/20261225T234453Z-release/perf-qemu-ab/`). A separately built `-O1` baseline completed the four-CPU extended qtest matrix with all extension families, process probes and `MSYNC_REBOOT` passing. The release driver now compares that stable `-O1` baseline with the candidate; the optimization level and exact image hashes remain in `perf-qemu-ab/summary.json` after completion.

M0 baseline notes: both the preserved dirty main snapshot (`m0-dirty-build.log`) and the clean integration worktree (`m0-clean-image.log`) currently fail compilation before G00 can start. The first has a missing `shared_page_get` forward declaration; the clean tracked tree has a `kill()` declaration conflict from `<sys/wait.h>`. `m0-clean-libc.log` confirms libc built successfully. These are baseline FAIL/diagnostics, not release-gate results.

M0 interface smoke: `docs/logs/m0-os-stats-abi.log` is a current AArch64 compiler check proving `os_stats_v1` is 280 bytes and `os_proc_info_v1` is 32 bytes with `-Wall -Wextra -Werror`.

M1 baseline after fixing only the kernel/libc wait-header collision: in WSL2 native `/tmp/os-lab-final-integration/os-kernel`, `cmake --build build --target libc -j4`, `cmake --build build --target image -j4`, then `QTEST_GUEST_LOG=docs/logs/m1-final-guest.log python3 docs/tools/qtests.py` all exited 0. Host markers were all present: `USERTESTS: OK`, `MMAPTEST: OK`, `SHELL_IO: OK`, `FILESYSTEM_SMOKE: OK`, `DEVICE_FILE: OK`, `CONSOLE_EOF: OK`. Guest log includes `init: environment verified`, `usertests: all tests succeeded`, both existing mmap COW regressions, `mmaptest: all tests succeeded`, shell file commands and Console EOF recovery. Build/image logs are `m1-libc-build.log` and `m1-image-build.log`. Snapshot was integration commit `a05d1ce7f273b5e790ac7ab530f9dc5a9ceb2bd2`; kernel ELF SHA-256 `ae7baea46d634d65fdad67b635deebf8486b6667fb50fb55844ddac7d94ae35f`; image SHA-256 `6ad2c3f28c07ff3102127a5efaa96a852354143d02d7b3efc8ef87b5c85f44dc`. This is only a baseline gate, not final G00–G11.

First G01 serial attempt and targeted reproduction: Lab1 PASS × 3 (`Usage` 1184/1187/1187); Lab2 FAIL/hang twice. Both guest runs end at `proc 2 exit` without `proc_test PASS`; no panic/failure text was captured. See `m1-lab2-gate-run1.log`, `m1-lab2-gate-run2.log`, `m1-lab2-repro-console.log`, and `m1-full-verify-console.log`. Lab3–Lab6 were not run after fail-fast. Root-cause investigation is active.

A2 owner-only evidence is recorded in its worktree and associates the QEMU image with source commit `d7b1182`: clean build, six official markers, and `proctest`/`execprobe` PASS. It remains an unmerged owner result and does not replace final integrated verification. Current limitations and integration requirements are listed in `FINAL-WORKLOG.md`.

| Gate | Command/profile | Commit | Log | Result |
|---|---|---|---|---|
| G00 | source audit + clean build | `e4be379`, native-WSL clean archive build; delivery audit and harness selftest | `docs/logs/head-e4be379-20261224T171505Z/` | PASS: exact-head official/extended build, delivery audit and harness registry/negative cases pass |
| G01 | Lab0–Lab6 official serial gates | `lab_gates.py` gates 1/2/3; host Lab5/6 suite | `clean-3b869f1-20261224T051008Z/os-kernel/docs/logs/g01-3b869f1-20261224T053805Z/` | PASS on exact commit `3b869f1`: Lab1 3/3, Lab2, Lab3, Lab5/6 host suite and spinlock checks completed |
| G02 | Final official QEMU suite | `QTEST_EXTENSIONS=0 python3 docs/tools/qtests.py` | `docs/logs/head-e4be379-20261224T171505Z/official-{host,guest}.log` | PASS on exact commit `e4be379` |
| G03 | D01–D28 + extension matrix | extended `qtests.py` registered families | `docs/logs/head-e4be379-20261224T171505Z/extended-{host,guest}.log`; `ipc-{host,guest}.log` | PARTIAL: exact commit passes registered IPC/CPU4 families, `PROCTEST`, D20 and selected D26 paths; broad untested allocation/Bonus cases remain |
| G04 | BA/BB/BC QEMU suites | extended registered FS/VM/stats/tools families | `docs/logs/final-verify/20261225T144353Z-quick/qemu-runs-1-cpu4-persistent0/run-01.log` | PARTIAL: candidate `a49e258` passes registered VM, V2 allocation experiment, and `MSYNC_REBOOT`; full BA/BB/BC edge and writeback-budget matrix remains open |
| G05 | fault injection/resource/concurrency | host Mock suites plus OOM, crash-cut and persistent resource checks | prior attempted runs under `docs/logs/final-verify/20261226T021725Z-release/`; fresh exact run pending | PARTIAL: official/Host Mock gates passed in prior runs. Exact `b35dc87` completed host and guest crash cuts, then stopped at the repeat stage because the official verifier removed the shared build directory. Full concurrency/error matrix remains open |
| G06 | crash/recovery independent images | host crash cuts plus guest raw-image crash cuts | prior run `docs/logs/final-verify/20261226T021725Z-release/guest-crash-cuts*/`; historical `docs/logs/final-verify/eb171b0-namespace/` | PARTIAL: exact `b35dc87` passed host crash cuts, 10 base-write cuts, rename (10), file replacement (8), and namespace create/unlink/link/truncate cuts. Current exact-source rerun is pending; indirect-boundary and empty-directory-overwrite rename cases remain open |
| G07 | 1/2/4 CPU profiles | exact extended qtests at CPU 1/2/4 | pending `b35dc87` release run; historical exact short matrix remains under `head-3b869f1-final-20261224T053456Z/` | IN PROGRESS: precommit current-kernel quick runs passed at 1/2/4; exact release-profile runs are pending |
| G08 | 30 Final + 10 image reuse | native-WSL repeat driver with process probes and stats stability | pending `b35dc87` release run | NOT RUN on current commit; prior `3b869f1` 30/30 + 10/10 is historical |
| G09 | performance A/B | five alternating baseline/candidate QEMU pairs | pending `b35dc87` release run | PARTIAL: one `-O1` baseline/candidate QEMU pair passed; five-pair exact-release run is pending |
| G10 | mixed guest pressure | `scripts/pressure_qemu.py --seconds 7200` | pending `b35dc87` release run | NOT RUN on current commit; historical summary evidence is not substituted for this run |
| G11 | fresh clone/release artifact/PDF | real local clone, full build and official regression | historical `docs/logs/g11-final-20261224T072502Z/`; interim PDF SHA-256 `f0218d3d6b8eb88bee67d6d7d210281b522afcc233fe7eed14b95b9beeea57dc` | IN PROGRESS: historical fresh-clone evidence is not current; rerun the G11 clean clone/build and bind the final PDF hash after exact-source release verification |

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
