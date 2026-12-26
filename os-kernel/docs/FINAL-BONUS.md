# LabFinal Bonus A/B/C Plan and Evidence

No Bonus item is marked complete until it has real guest behavior, boundary/error tests, resource/lifecycle tests, and a current log on the release commit.

The current exact release source is `b35dc879cf8aece3489691bccb6f7b21616f8d86`, with kernel/guest implementation from `1dd94e0`, Host Mock/verifier fixes, and a shared-writeback budget regression. Earlier `a49e258` and `eb171b0` guest evidence below is historical; namespace create/unlink/link/truncate cuts passed at `eb171b0` and await a current exact-source rerun. The full release profile is pending after an `-O0` performance-baseline startup failure was corrected to use a stable `-O1` baseline.

## Bonus A — Unix filesystem

BA1 `pread64/pwrite64`; BA2 `ftruncate/truncate`; BA3 `fsync/fdatasync`; BA4 `getcwd`; BA5 `linkat`; BA6 atomic `renameat`; BA7 `statfs/fstatfs`; BA8 `O_SYNC/O_DSYNC`; BA9 `getdents64`; BA10 strengthened `*at`/FD extension; BA11 bounded resource recovery.

A3 source/test record: `docs/A3-FSFD-IMPLEMENTATION.md`. Guest BA assertions are in `src/user/usertests/main.c`; host inode/cache/file-I/O/file-table regressions are under `src/fs/bench/`.

Static rename transaction accounting gives a seven-distinct-home-block upper bound. Cross-directory insertion at an indirect-map boundary uses three directory-content blocks, two parent inode-table blocks, one indirect-mapping block, and one bitmap block. Cross-directory replacement of an empty directory uses three directory-content blocks, three inode-table blocks, and one bitmap block. `OP_MAX_NUM_BLOCKS=10`; both the 1000- and 4096-filesystem-block layouts use one bitmap block. This source-level budget is separate from crash-recovery evidence and does not close untested rename boundary cases.

| Item | Evidence | Status |
|---|---|---|
| BA1, BA2, BA4–BA10 | exact extended QEMU `EXTENSION_IO/PATH/FS` and course markers | PASS for registered QEMU case set |
| BA3 | `fsync/fdatasync` sync the shared-page registry and commit through the teaching block-device model; registered `fs-shared-fsync-inode` and `fs-shared-fsync-enospc` cases | PASS for registered cases; exact release rerun pending |
| BA6 crash injection | Earlier exact candidate `5bffd4d` rename logs plus historical `docs/logs/final-verify/eb171b0-namespace/` | IN PROGRESS: namespace operations pass at `eb171b0` (6/8/6/6 writes; 2/3/2/2 distinct home blocks); exact `b35dc87` release rerun is pending. Earlier directory-move and regular-file-replacement cuts pass. Indirect-boundary and empty-directory-overwrite rename cases remain open |
| BA11 | Host file-table exhaustion/concurrency, ENOSPC/reclaim/retry, guest EMFILE rollback; `a3-file-table.log`, `a3-file-io.log`, `a3-qemu.log` | PASS for tested cases |

## Bonus B — VM mapping

BB1 `mprotect`; BB2 `msync`; BB3 shared anonymous backing objects; BB4 per-process hole allocator; BB5 shared file dirty/coherence; BB6 `madvise(MADV_DONTNEED)`; BB7 VM/fault/page statistics; BB8 guard/NX/permission behavior.

Historical exact-candidate evidence: `a49e258` passed `VM_BONUS`, `EXTENSION_VM`, V2 stats, the allocation experiment and the two-boot `MSYNC_REBOOT` check in `docs/logs/final-verify/20261225T144353Z-quick/`. A later precommit four-CPU extended QEMU run passed after the VirtIO stack-buffer fix; the exact `b35dc87` release rerun and remaining shared-alias/error lifecycle cases remain open.

Outstanding BB acceptance evidence confirmed against `spec.md`:

- The candidate adds versioned `os_stats_v2` (288-byte V1-prefix ABI) with `physical_page_allocations`, counting successful physical-frame allocations since boot, while preserving the 280-byte V1 snapshot. The current VM guest experiment measures a 64 MiB lazy reservation, sparse touches and fork/COW: `reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`.
- BB2 has same-boot `msync(MS_SYNC/MS_ASYNC)` behavior and boundary/flag checks plus a dedicated raw-image two-boot test. The guest writes a shared mapping, calls `msync(MS_SYNC)`, then blocks; the host kills QEMU before `munmap`/exit; the second boot checks the file bytes on the same private image. Exact candidate evidence appears in the QEMU log above.
- BB5 writeback is chunked to at most four data blocks per transaction, with current `OP_MAX_NUM_BLOCKS=10`. The Host Mock `inode_write_test` direct-to-indirect-boundary case captures the committed log header and verifies a four-data-block transaction uses exactly 7 distinct blocks (four data, indirect, bitmap and inode-table), below the limit of 10. The exact-commit host test passed at `b35dc87` (`docs/logs/shared-writeback-budget-host-20261226.log`); the exact release rerun and complete shared-alias/error lifecycle matrix remain pending.

Accordingly BB1–BB8 remain `PARTIAL` until worst-case shared-writeback budget evidence and the remaining rubric/quantitative experiments have current evidence on the release commit.

## Bonus C — observability and tools

Versioned stats ABI, `getppid`, constrained `kill`, monotonic `nanosleep`, process/VM/FS/block snapshots, and real guest `ps`, `kill`, `sleep`, `free`, `vmstat`, `df`, `iostat`, `pwd`, `rm`, `touch`, `wc`, `mv`, `ln` tools.

The historical `a49e258` extended run reports `EXTENSION_TOOLS: OK`, and the `tools-commands` guest case executes the installed aliases and lifecycle commands. The exact `b35dc87` release rerun is pending. Full BC error/resource matrix remains open.

Other subsystem evidence tables are maintained by their owners. A3 logs are copied into `docs/logs/` only after the final rerun on the current source.
