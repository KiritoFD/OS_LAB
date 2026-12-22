# LabFinal Release Report

## Source

Integration commit: `ed6577089669712da84afdda4a616137a9900cc4`.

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
- CPU profiles: four-CPU and one-CPU extended Final passed. The two-CPU base
  Final passed with a 180-second boot-ready timeout; the first attempt expired
  during the built-in disk check at the old 60-second limit. The full extended
  two-CPU profile is still pending.

Raw release evidence is under `docs/logs/release-20261222T220017Z-1e466a3/`;
host evidence is under `docs/logs/host-fs-20261222T213002Z/`.

## Open release gates

The complete D01–D28 matrix, deterministic kernel fault injection, guest crash
cuts, paired QEMU performance A/B, 30-run/10-reuse completion, two-hour mixed
pressure, fresh-clone verification, and current PDF regeneration are not
claimed complete until their own current logs are present. See
`FINAL-VALIDATION.md` and `FINAL-COVERAGE.md`.
