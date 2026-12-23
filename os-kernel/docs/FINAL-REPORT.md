# LabFinal Release Report

## Source

Integration HEAD: `ad10fa6fe83f2e547b7eb0449e047ee84be05ff9`.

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
  current-HEAD logs are `audit-053628a.log` and
  `harness-selftest-053628a.log`; capacity cases are in
  `capacity-1e466a3.log`.
- CPU profiles: the exact extended Final passed on four, two and one CPUs. The
  initial two-CPU attempt expired during the built-in disk check at the old
  60-second limit; the corrected 180-second boot-ready profile passed.
- Serial Lab/host gate: PASS at `d52238b`; Lab1 3/3, Lab2, Lab3, I/O/MBR,
  expanded host FS suites and the final official regression all completed.
- Fresh clone: bundle clone at `dcd3094` passed clean build and official QEMU;
  the delivery audit passed at current HEAD.
- Paired real-QEMU A/B: five alternating read/write pairs are recorded under
  `docs/logs/perf-qemu-ab-5pairs/`. Median cycles were 186.43M→175.41M for read
  and 1263.88M→1208.08M for write. Variation is substantial; this measures only
  the built-in 2 MiB sequential disk check and does not close the full FS/VM
  performance matrix.
- Repeat evidence: the 30-run wrapper timed out after 18 consecutive PASS runs.
  Persistent-image retries exposed intermittent shell faults and eventual
  ENOSPC; a corrected retry and per-family block/inode snapshots are active to
  diagnose cumulative resource use.
- Two-hour pressure: the captured run exited 0 after 243 segments over 7,211.48
  seconds and post-pressure smoke passed. Native temporary raw logs were not
  retained, so this remains partial evidence.

Raw release evidence is under `docs/logs/release-20261222T220017Z-1e466a3/`;
host evidence is under `docs/logs/host-fs-20261222T213002Z/`.

## Open release gates

The complete D01–D28 matrix, deterministic kernel fault injection and guest
crash cuts remain open. The 30-run/10-reuse repeat and two-hour mixed pressure
jobs are in progress; the QEMU A/B is partial. Fresh-clone build and official
QEMU passed at `dcd3094`; current-HEAD audit passed at `c6a5867`. See
`FINAL-VALIDATION.md` and `FINAL-COVERAGE.md`.
