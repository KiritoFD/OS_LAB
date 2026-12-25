# LabFinal Release Report

## Source

Release source SHA is recorded in each exact QEMU/host evidence manifest and
in the fresh-clone `clone-meta.log`; this report is generated from the
`final-hardening` release checkout.

Guest QEMU artifacts and logs are bound to immutable exact-commit archives;
the current short matrix is exact `3b869f1`; release-scale repeat evidence is
complete for the business tree.

### Isolated VM candidate update — 2026-12-25

The separate `final/vm-release` worktree now has BB7 V2 physical-page
allocation statistics and a dedicated `msync` persistence regression. Exact
candidate `a49e258` passed the host quick stages, extended image build and
four-CPU extended QEMU (`QTEST_EXIT=0`). Its guest measured a 64 MiB lazy
reservation as 16,384 pages with zero untouched physical allocations, four
allocations for sparse touches, and 13 physical-frame allocations during the
fork/COW workload. The same run performed `msync(MS_SYNC)`, stopped QEMU before
unmap/exit, rebooted the same private image, and printed
`MSYNC_REBOOT_STAGE ... result=PASS` for both prepare and reboot-check followed
by `MSYNC_REBOOT: OK`. Raw evidence is in
`docs/logs/final-verify/20261225T144353Z-quick/`. This is candidate evidence,
not a claim that the whole release tree or every BB rubric case has passed.

The original dirty main worktree was preserved separately. Release builds use
fresh native-WSL source snapshots and independent disk images.

## Current verified results

- Exact `3b869f1` official QEMU, CPU4 extended QEMU, IPC, OOM and `proctest`
  runs passed; CPU1/CPU2 source-equivalent profiles also passed.
- Exact `3b869f1` Lab1–Lab3 serial gates passed (Lab1 3/3), and the host Lab5/6
  suite passed, including 22/22 cache crash cuts and UBSan-enabled FS tests.
- Exact guest WAL crash cuts passed for ordinals 1–10 on independent raw
  images: every reboot recovered a whole OLD or NEW file, wrote a recovery
  file, and verified it on a third boot. This is the course block-device model,
  not a physical power-loss guarantee.
- Delivery audit and harness negative/registry tests pass in the exact-head
  short evidence. A real fresh clone at final commit `f8976bf` passed audit,
  clean build/image and official QEMU; the PDF artifact is SHA-bound in
  `FINAL-VALIDATION.md`.
- An exact real-QEMU A/B driver recorded five alternating baseline/candidate
  pairs with raw disk cycles and per-family extension timings. The measured
  workload remains narrower than the full filesystem/VM benchmark matrix.
- Exact `3b869f1` repeat evidence passed 30/30 independent-image runs and
  10/10 persistent-image runs with stable per-family inode/block snapshots.
- The release tree includes an executable mixed guest pressure driver; its
  long-duration result is recorded only after the current release run completes.

Raw release evidence is under `docs/logs/release-20261222T220017Z-1e466a3/`;
host evidence is under `docs/logs/host-fs-20261222T213002Z/`.

## Open release gates

The full Bonus A/B/C edge matrix, complete allocation-site OOM matrix, worst-case
shared-writeback budget evidence, and all namespace crash cuts remain open.
G10 mixed-pressure evidence is pending the current release run; no historical
pressure log is substituted for it.
G08 is closed; G09 remains partial because the A/B workload is narrower than
the complete filesystem/VM benchmark matrix. See
`FINAL-VALIDATION.md` and `FINAL-COVERAGE.md`; no G00–G11 completion claim is
made yet.
