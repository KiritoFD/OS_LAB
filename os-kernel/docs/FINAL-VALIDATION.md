# LabFinal G00–G11 Validation Record

Each release claim below is tied to the exact integration commit and a raw log. Earlier M0/M1 entries remain historical diagnostics and are not used as current release proof.

## Current release evidence

Current integration baseline: `d7ecc53f73c8f9bcb1a98f34b815062ef3e7a93b` (`final-hardening`). The isolated release candidate is on branch `final/vm-release`; current committed source is `eb171b0e2540bc7adcc8abb8ab2d5ddbff98ce4e`.

The guest release images in the evidence directory were built at parent
commit `1e466a3f802776344fbbcd679d7216613530ae3d`; the commits after it close
host-only serial verification and test-harness gaps without changing kernel or
user guest behavior. The serial host gate below was rerun from the final source.

- Earlier native-WSL official, process/Exec and extended-image evidence remains historical under `docs/logs/release-20261222T220017Z-1e466a3/` and `docs/logs/final-verify/20261225T144353Z-quick/`; it is not release proof for `eb171b0`.
- Exact-source validation for `eb171b0` is running through `scripts/verify-final.sh --profile release --runs 30 --reuse-runs 10 --duration-seconds 7200`. That run includes the official gates, Host Mock tests, all WAL crash-cut families, CPU 1/2/4, performance A/B, independent and persistent-image matrices, and mixed pressure. Its final log directory and per-stage status will be recorded after completion.
- Before that full run, the four namespace crash-cut operations on the committed source each recovered only complete OLD/NEW states: create 6 WAL writes/2 distinct home blocks; unlink 8/3; link 6/2; truncate 6/2. Each stays within `OP_MAX_NUM_BLOCKS=10`. The full profile is repeating these cuts and preserving them in its release evidence directory.

### 2026-12-25 isolated VM integration preflight

- The dirty `main` worktree was left untouched. A clean `final/vm-release` worktree was created at `d7ecc53`. `git diff --name-only e4be379..d7ecc53` contains only `os-kernel/docs/FINAL-VALIDATION.md`; VM guest source is unchanged from the exact `e4be379` logs listed below. Those logs remain inherited evidence, not a fresh d7 runtime run.
- On the d7 candidate, Windows host checks passed: delivery audit (301 required files, 988 scanned text files, 40 executable entry points, zero broken local links), upstream snapshot blob hashes (`snapshot_sha256_ok=1` for all four inputs), and harness positive/negative self-test (`QTEST_HARNESS_SELFTEST: OK`). The upstream comparison still prints expected source differences because the current tree adds extension tests/programs; it is not run with `--check` by the quick profile.
- Native-WSL quick profile passed those host checks and extended CMake configure, then stopped in `extended-libc` with `Wsl/Service/E_UNEXPECTED`. Follow-up `wsl.exe -l -v` reports distro `ext4` `Stopped`; no QEMU was launched for this attempt. This preflight is blocked, not a VM pass. Re-run quick profile and current-head QEMU markers when WSL is operational.
- Recovery: `chkdsk H: /scan` initially reported NTFS issues; after WSL shutdown and scan, a byte-identical VHDX backup was made at `G:\wsl-recovery\ext4-20261225\ext4.vhdx` (SHA-256 `140083F25A05E816B54EE3A441910D26D199987AAAA2584BB66CAF414BBEAADD`). The original `ext4` then booted normally. On the recovered WSL host, exact commit `4f92a54` passed all host stages, extended image build, and four-CPU QEMU: `VM_BONUS: OK`, `EXTENSION_VM: OK`, `EXTENSION_TOOLS: OK`, `EXTENSION_OOM: OK`, `QTEST_EXIT=0`; guest `vm_page_allocation_experiment` reported `reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`. Raw exact-commit evidence is `docs/logs/final-verify/20261225T134734Z-quick/`.
- Exact candidate `a49e258` quick rerun after V2 stats and the msync reboot test: delivery audit, upstream normalized-hash comparison, harness-negative test, image-capacity test, registry validation, extended libc/image build and four-CPU extended QEMU all PASS. `run-01.log` has `QTEST_EXIT=0`, `VM_BONUS: OK`, `EXTENSION_VM: OK`, `EXTENSION_TOOLS: OK`, `EXTENSION_OOM: OK`; guest evidence reports `vm_page_allocation_experiment: OK reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`. The same run prints `MSYNC_REBOOT_STAGE stage=prepare result=PASS`, `MSYNC_REBOOT_STAGE stage=reboot-check result=PASS`, and `MSYNC_REBOOT: OK`. Full logs: `docs/logs/final-verify/20261225T144353Z-quick/`.

### 2026-12-26 committed release candidate `eb171b0`

- The release candidate is committed at `eb171b0e2540bc7adcc8abb8ab2d5ddbff98ce4e`. A watchpoint traced the stale-byte quick failure to a four-kilobyte kernel-stack overrun during `inode_clear`; its native-width 141-entry free-block list crossed into the adjacent shared zero page. The list and `free_many` interface now use the on-disk `u32` block-number width, leaving substantially more kernel-stack headroom.
- The host FS/Mock suite, cache crash cuts (22/22), and the targeted `inode_clear_test` all pass with that narrower free-block list. Precommit extended QEMU quick runs passed at CPUs 1, 2 and 4 after the stack fix; the active release profile is rerunning those gates against the exact commit.
- Current-source namespace crash cuts pass and are archived under `docs/logs/final-verify/eb171b0-namespace/`: create 6 writes/2 home blocks, unlink 8/3, link 6/2, and truncate 6/2; each stayed within the 10-block operation budget, recovered atomic OLD/NEW state, and passed its postcheck.
- Exact-commit release command: `bash scripts/verify-final.sh --profile release --runs 30 --reuse-runs 10 --duration-seconds 7200`. It is in progress; the final profile result is recorded below after all stages complete.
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
| G05 | fault injection/resource/concurrency | host Mock suites plus OOM, crash-cut and persistent resource checks | `docs/logs/host-3b869f1-20261224T053827Z/`; `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log` | PARTIAL: exact-host FS/UBSan and selected deterministic failure paths pass; pressure testing is disabled by explicit user direction; full concurrency/error matrix remains open |
| G06 | crash/recovery independent images | host crash cuts plus guest raw-image crash cuts | `docs/logs/host-3b869f1-20261224T053827Z/cache_crash_test.log`; `docs/logs/g06-3b869f1-20261224T051008Z/cuts/summary.json`; `docs/logs/ba6-rename-crash-20261226-final/`; `docs/logs/final-verify/eb171b0-namespace/` | IN PROGRESS: 22/22 host cuts; earlier exact candidates passed directory-move and regular-file-replacement WAL cuts; current `eb171b0` namespace create/unlink/link/truncate cuts all pass with atomic OLD/NEW recovery and postchecks. The active release profile is rerunning the full current-source WAL matrix. Indirect-boundary and empty-directory-overwrite rename cases remain open |
| G07 | 1/2/4 CPU profiles | exact extended qtests at CPU 1/2/4 | `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu{1,2,4}-{host,guest}.log`; `head-e4be379-20261224T171505Z/` | PASS on exact `3b869f1` 1/2/4 short matrix; current `e4be379` CPU4 rerun passes |
| G08 | 30 Final + 10 image reuse | native-WSL repeat driver with process probes and stats stability | current exact-commit release profile; final path recorded after completion | IN PROGRESS: the release profile will run 30 independent and 10 persistent cases on `eb171b0`; prior `3b869f1` 30/30 + 10/10 remains historical |
| G09 | performance A/B | five alternating baseline/candidate QEMU pairs | current exact-commit release profile; final path recorded after completion | IN PROGRESS: the release profile will run five alternating current-candidate QEMU pairs; older medians are historical only |
| G10 | mixed guest pressure | `scripts/pressure_qemu.py --seconds 7200` | current exact-commit release profile; final path recorded after completion | IN PROGRESS: the release profile will run 7200 seconds of mixed guest pressure on `eb171b0`; historical summary evidence is not substituted for this run |
| G11 | fresh clone/release artifact/PDF | real local clone, full build and official regression | historical `docs/logs/g11-final-20261224T072502Z/`; current report `docs/24300240055-final.pdf` SHA-256 `203c5ed949305be8b0ad225935dde9b9a9e3e3e11a5c06ac6ac96e4e4aa4e302` | IN PROGRESS: the current report/PDF now states the `eb171b0` release run is pending; fresh-clone/build checks and final PDF regeneration/hash remain after the release profile |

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
