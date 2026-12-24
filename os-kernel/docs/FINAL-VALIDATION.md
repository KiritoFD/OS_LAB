# LabFinal G00–G11 Validation Record

Each release claim below is tied to the exact integration commit and a raw log. Earlier M0/M1 entries remain historical diagnostics and are not used as current release proof.

## Current release evidence

Current integration HEAD: `ad10fa6fe83f2e547b7eb0449e047ee84be05ff9`.

The guest release images in the evidence directory were built at parent
commit `1e466a3f802776344fbbcd679d7216613530ae3d`; the commits after it close
host-only serial verification and test-harness gaps without changing kernel or
user guest behavior. The serial host gate below was rerun from the final source.

- Exact native-WSL extended-image build and QEMU suite: `docs/logs/release-20261222T220017Z-1e466a3/extended-*`; all base markers, registered extension families, tool aliases, and the 1000-iteration pressure family passed on 4 CPUs; the one-CPU profile also passed.
- Exact native-WSL official-image build and QEMU suite: `docs/logs/release-20261222T220017Z-1e466a3/official-*`; all official Final markers passed on the default image.
- Exact process/Exec probe: `docs/logs/release-20261222T220017Z-1e466a3/process-runner.log`; process probe passed and Lab2 passed 20/20.
- The registered guest matrix is current and real. It does not by itself close the broader D01–D28, crash-cut, performance, 30/10-repeat, or two-hour gates; those remain explicitly pending below until independently run.

M0 baseline notes: both the preserved dirty main snapshot (`m0-dirty-build.log`) and the clean integration worktree (`m0-clean-image.log`) currently fail compilation before G00 can start. The first has a missing `shared_page_get` forward declaration; the clean tracked tree has a `kill()` declaration conflict from `<sys/wait.h>`. `m0-clean-libc.log` confirms libc built successfully. These are baseline FAIL/diagnostics, not release-gate results.

M0 interface smoke: `docs/logs/m0-os-stats-abi.log` is a current AArch64 compiler check proving `os_stats_v1` is 280 bytes and `os_proc_info_v1` is 32 bytes with `-Wall -Wextra -Werror`.

M1 baseline after fixing only the kernel/libc wait-header collision: in WSL2 native `/tmp/os-lab-final-integration/os-kernel`, `cmake --build build --target libc -j4`, `cmake --build build --target image -j4`, then `QTEST_GUEST_LOG=docs/logs/m1-final-guest.log python3 docs/tools/qtests.py` all exited 0. Host markers were all present: `USERTESTS: OK`, `MMAPTEST: OK`, `SHELL_IO: OK`, `FILESYSTEM_SMOKE: OK`, `DEVICE_FILE: OK`, `CONSOLE_EOF: OK`. Guest log includes `init: environment verified`, `usertests: all tests succeeded`, both existing mmap COW regressions, `mmaptest: all tests succeeded`, shell file commands and Console EOF recovery. Build/image logs are `m1-libc-build.log` and `m1-image-build.log`. Snapshot was integration commit `a05d1ce7f273b5e790ac7ab530f9dc5a9ceb2bd2`; kernel ELF SHA-256 `ae7baea46d634d65fdad67b635deebf8486b6667fb50fb55844ddac7d94ae35f`; image SHA-256 `6ad2c3f28c07ff3102127a5efaa96a852354143d02d7b3efc8ef87b5c85f44dc`. This is only a baseline gate, not final G00–G11.

First G01 serial attempt and targeted reproduction: Lab1 PASS × 3 (`Usage` 1184/1187/1187); Lab2 FAIL/hang twice. Both guest runs end at `proc 2 exit` without `proc_test PASS`; no panic/failure text was captured. See `m1-lab2-gate-run1.log`, `m1-lab2-gate-run2.log`, `m1-lab2-repro-console.log`, and `m1-full-verify-console.log`. Lab3–Lab6 were not run after fail-fast. Root-cause investigation is active.

A2 owner-only evidence is recorded in its worktree and associates the QEMU image with source commit `d7b1182`: clean build, six official markers, and `proctest`/`execprobe` PASS. It remains an unmerged owner result and does not replace final integrated verification. Current limitations and integration requirements are listed in `FINAL-WORKLOG.md`.

| Gate | Command/profile | Commit | Log | Result |
|---|---|---|---|---|
| G00 | source audit + clean build | `3b869f1`, native-WSL clean archive build; delivery audit and harness selftest | `docs/logs/head-3b869f1-final-20261224T053456Z/`; exact build `clean-3b869f1-20261224T051008Z` | PASS: exact-head official/extended build, delivery audit and harness registry/negative cases pass |
| G01 | Lab0–Lab6 official serial gates | `lab_gates.py` gates 1/2/3; host Lab5/6 suite | `clean-3b869f1-20261224T051008Z/os-kernel/docs/logs/g01-3b869f1-20261224T053805Z/` | PASS on exact commit `3b869f1`: Lab1 3/3, Lab2, Lab3, Lab5/6 host suite and spinlock checks completed |
| G02 | Final official QEMU suite | `QTEST_EXTENSIONS=0 python3 docs/tools/qtests.py` | `docs/logs/head-3b869f1-final-20261224T053456Z/official-{host,guest}.log` | PASS on exact commit `3b869f1` |
| G03 | D01–D28 + extension matrix | extended `qtests.py` registered families | `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu4-{host,guest}.log`; `ipc-{host,guest}.log` | PARTIAL: exact commit passes registered 1/2/4/IPC families, `PROCTEST`, D20 and selected D26 paths; broad untested allocation/Bonus cases remain |
| G04 | BA/BB/BC QEMU suites | extended registered FS/VM/stats/tools families | `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log` | PARTIAL: registered exact-head behavior passes; full BA/BB/BC edge and quantitative matrix remains open |
| G05 | fault injection/resource/concurrency | host Mock suites plus guest pressure, OOM and persistent resource checks | `docs/logs/host-3b869f1-20261224T053827Z/`; `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu4-guest.log` | PARTIAL: exact-host FS/UBSan and selected deterministic failure paths pass; full concurrency/error matrix remains open |
| G06 | crash/recovery independent images | host crash cuts plus guest raw-image crash cuts | `docs/logs/host-3b869f1-20261224T053827Z/cache_crash_test.log`; `docs/logs/g06-3b869f1-20261224T051008Z/cuts/summary.json` | PARTIAL: 22/22 host cuts and 10 guest WAL cuts with third-boot postcheck pass; create/rename/truncate/link/unlink crash matrix remains open |
| G07 | 1/2/4 CPU profiles | exact extended qtests at CPU 1/2/4 | `docs/logs/head-3b869f1-final-20261224T053456Z/extended-cpu{1,2,4}-{host,guest}.log`; `cpu2-ipc-ed37f64-20261224T033519Z/` | PASS on exact `3b869f1` short matrix; CPU2 isolated rerun passed on source-equivalent `ed37f64` |
| G08 | 30 Final + 10 image reuse | native-WSL repeat driver with process probes and stats stability | `docs/logs/repeat-3b869f1-20261224T053522Z/` | PASS on exact business commit `3b869f1`: 30/30 independent images and 10/10 persistent reuse; `persistent_stats_consistent=1` |
| G09 | performance A/B | five alternating baseline/candidate QEMU pairs | `docs/logs/perf-01a4718-20261224T064546Z/evidence/summary.json` | PARTIAL: five real-QEMU alternating pairs completed. Candidate medians: disk read −5.08%, disk write −0.77%, FS −2.45%, pipe −10.82%, VM −6.11%; course +2.32%, pressure +0.05%, and broader workloads remain |
| G10 | 2-hour mixed guest pressure | mixed pressure workload, 7200 seconds | `docs/logs/pressure-2h-20261222T230227Z-summary.log` | PARTIAL: captured run exited 0 after 243 segments/7211.48 seconds and post-pressure smoke passed; native raw logs were not retained |
| G11 | fresh clone/release artifact/PDF | real local clone, full build and official regression | `docs/logs/g11-final-20261224T072502Z/`; `FINAL-REPORT.pdf` SHA `15ac8c86cf54b41e1327e54a22fe100fad99bbea637868ce8e379923b6a3832e` | PASS for fresh clone/audit/build/official QEMU on final commit `f8976bf`; PDF artifact is generated and hashed; source-delivery bundle review remains |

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
