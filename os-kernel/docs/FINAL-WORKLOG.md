# LabFinal G00–G11 Worklog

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
  all real guest/long-pressure tests.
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
| A5 Verification | D23–24, D27; harness, tests, documents and evidence | `final/verify` | baseline and harness work in progress; latest blocker in `FINAL-VALIDATION.md` |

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
