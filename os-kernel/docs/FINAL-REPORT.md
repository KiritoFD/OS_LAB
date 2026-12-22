# LabFinal Release Report

## Source

Integration HEAD: `e8e74cda72cefb01ce9bb3fff59212f3a8fd9fe2`.

Guest QEMU artifacts were built at parent `1e466a3f802776344fbbcd679d7216613530ae3d`; subsequent changes are host-verification and test-only fixes, and the serial host gate was rerun from this final source.

The original dirty main worktree was preserved separately. Release builds use
fresh native-WSL source snapshots and independent disk images.

## Current verified results

- Official 1000-block image: base Final QEMU suite passed.
- Extended 4096-block image: base Final plus registered ABI, FD, path, I/O,
  pipe, VM, process, Exec, course, FS, poll, tools and pressure families passed
  on four CPUs.
- Process/Exec probe: PASS; Lab2 repeated 20/20 on the integrated source.
- Host FS verification: cache 23/23, inode 8/8, file I/O, file-table exhaustion
  and concurrency, and 22/22 cache crash cuts passed.
- Delivery audit, image-capacity scenarios and harness negative tests passed;
  logs are `audit-1e466a3.log`, `capacity-1e466a3.log` and
  `harness-selftest-1e466a3.log`.
- CPU profiles: the exact extended Final passed on four, two and one CPUs. The
  initial two-CPU attempt expired during the built-in disk check at the old
  60-second limit; the corrected 180-second boot-ready profile passed.

Raw release evidence is under `docs/logs/release-20261222T220017Z-1e466a3/`;
host evidence is under `docs/logs/host-fs-20261222T213002Z/`.

## Open release gates

The complete D01–D28 matrix, deterministic kernel fault injection and guest
crash cuts remain open. The 30-run/10-reuse repeat, paired QEMU performance A/B,
and two-hour mixed pressure jobs are in progress. Fresh-clone build and official
QEMU passed at `dcd3094`; current-HEAD audit passed at `e8e74cd`. See
`FINAL-VALIDATION.md` and `FINAL-COVERAGE.md`.
