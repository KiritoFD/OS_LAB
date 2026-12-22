# LabFinal G00–G11 Validation Record

This file is intentionally initialized with no PASS claims. Each gate will be filled only after running its command against the final integration commit and preserving the raw log, environment, image hash, CPU profile and exit status.

M0 baseline notes: both the preserved dirty main snapshot (`m0-dirty-build.log`) and the clean integration worktree (`m0-clean-image.log`) currently fail compilation before G00 can start. The first has a missing `shared_page_get` forward declaration; the clean tracked tree has a `kill()` declaration conflict from `<sys/wait.h>`. `m0-clean-libc.log` confirms libc built successfully. These are baseline FAIL/diagnostics, not release-gate results.

M0 interface smoke: `docs/logs/m0-os-stats-abi.log` is a current AArch64 compiler check proving `os_stats_v1` is 280 bytes and `os_proc_info_v1` is 32 bytes with `-Wall -Wextra -Werror`.

M1 baseline after fixing only the kernel/libc wait-header collision: in WSL2 native `/tmp/os-lab-final-integration/os-kernel`, `cmake --build build --target libc -j4`, `cmake --build build --target image -j4`, then `QTEST_GUEST_LOG=docs/logs/m1-final-guest.log python3 docs/tools/qtests.py` all exited 0. Host markers were all present: `USERTESTS: OK`, `MMAPTEST: OK`, `SHELL_IO: OK`, `FILESYSTEM_SMOKE: OK`, `DEVICE_FILE: OK`, `CONSOLE_EOF: OK`. Guest log includes `init: environment verified`, `usertests: all tests succeeded`, both existing mmap COW regressions, `mmaptest: all tests succeeded`, shell file commands and Console EOF recovery. Build/image logs are `m1-libc-build.log` and `m1-image-build.log`. Snapshot was integration commit `a05d1ce7f273b5e790ac7ab530f9dc5a9ceb2bd2`; kernel ELF SHA-256 `ae7baea46d634d65fdad67b635deebf8486b6667fb50fb55844ddac7d94ae35f`; image SHA-256 `6ad2c3f28c07ff3102127a5efaa96a852354143d02d7b3efc8ef87b5c85f44dc`. This is only a baseline gate, not final G00–G11.

First G01 serial attempt and targeted reproduction: Lab1 PASS × 3 (`Usage` 1184/1187/1187); Lab2 FAIL/hang twice. Both guest runs end at `proc 2 exit` without `proc_test PASS`; no panic/failure text was captured. See `m1-lab2-gate-run1.log`, `m1-lab2-gate-run2.log`, `m1-lab2-repro-console.log`, and `m1-full-verify-console.log`. Lab3–Lab6 were not run after fail-fast. Root-cause investigation is active.

A2 owner-only evidence is recorded in its worktree and associates the QEMU image with source commit `d7b1182`: clean build, six official markers, and `proctest`/`execprobe` PASS. It remains an unmerged owner result and does not replace final integrated verification. Current limitations and integration requirements are listed in `FINAL-WORKLOG.md`.

| Gate | Command/profile | Commit | Log | Result |
|---|---|---|---|---|
| G00 | source audit + clean build | `pwsh -NoProfile -File scripts/verify-final-wsl.ps1 -Profile quick -Cpus 4` | `docs/logs/final-verify/20261222T190916Z-quick/` | Audit/upstream/negative/capacity/registry/configure/libc PASS; image build FAIL at `sysproc.c` (`kill` prototype conflict). No image/QEMU. AArch64 `finaltests` target PASS at `current-extension-build-final/`. |
| G01 | Lab0–Lab6 official serial gates | M1 source copy: `python3 docs/tools/lab_gates.py --gate 2 --runs 1 --timeout 300` | `docs/FINAL-M1-LAB2-REPRO.md`, `docs/logs/final-verify/m1-lab2-rebuilt-424388f5cfc745c48b6e0021b5f43003/` | FAIL: QEMU remained alive, emitted no serial bytes for the remaining 300 s after `proc 2 exit`, and missed `proc_test PASS`; no panic/fail output |
| G02 | Final official QEMU suite | blocked until image build succeeds | pending | BLOCKED; no QEMU image; `vm_bonus_test: OK` is a required marker, not observed |
| G03 | D01–D28 + extension matrix | extension source registry and host protocol self-tests | quick-profile logs; `FINAL-COVERAGE.md` | PARTIAL; source-level coverage exists, guest cases blocked; D01–D28 not closed |
| G04 | BA/BB/BC QEMU suites | blocked pending owner implementations and image | pending | BLOCKED; frozen ABI is compiled, syscall functionality not implemented/verified |
| G05 | fault injection/resource/concurrency | host cache/inode Mock tests, harness negative cases, registered guest pressure family | `docs/logs/final-verify/host-mock-base/` | PARTIAL: cache 23/23, inode 8/8, host stress tests pass; guest and allocation-fault coverage blocked |
| G06 | crash/recovery independent images | 22-write-point host Mock crash test | `docs/logs/final-verify/host-mock-base/cache_crash_test.log` | PARTIAL: all 22 host Mock cuts recovered; guest raw-image crash cuts/restart consistency not run |
| G07 | 1/2/4 CPU profiles | isolated M1 Lab2 reproduction on 4 CPUs; A5 driver supports 1/2/4 | M1 reproduction report/raw log | PARTIAL: 4-CPU Lab2 stall reproduced; 1/2 CPU not run |
| G08 | 30 Final + 10 image reuse | private per-run/reuse image driver added; blocked until image build succeeds | pending | BLOCKED; no QEMU image |
| G09 | performance A/B | pending | pending | BLOCKED; no bootable image or comparable QEMU guest benchmark |
| G10 | 2-hour mixed guest pressure | stress/release profile driver | pending | BLOCKED; no bootable image |
| G11 | fresh clone/release artifact/PDF | `git clone --no-checkout file:///mnt/g/GitHub/OS_LAB`, checkout `final/verify`, run host checks under `/tmp` | `docs/logs/final-verify/fresh-clone-host.log` | PARTIAL: fresh branch checkout audit, upstream manifest, host negative, mkfs capacity and Mock-evidence checks PASS; clean kernel/image build and PDF/release remain blocked |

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
