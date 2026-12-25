# LabFinal Bonus A/B/C Plan and Evidence

No Bonus item is marked complete until it has real guest behavior, boundary/error tests, resource/lifecycle tests, and a current log on the release commit.

Current exact guest evidence is tied to the current release evidence listed in `FINAL-VALIDATION.md`. Registered functional extension families and tool aliases have passed; the pressure family is retained but excluded from active verification by user direction. Complete rubric-level BA/BB/BC matrices and namespace crash cuts remain open.

## Bonus A — Unix filesystem

BA1 `pread64/pwrite64`; BA2 `ftruncate/truncate`; BA3 `fsync/fdatasync`; BA4 `getcwd`; BA5 `linkat`; BA6 atomic `renameat`; BA7 `statfs/fstatfs`; BA8 `O_SYNC/O_DSYNC`; BA9 `getdents64`; BA10 strengthened `*at`/FD extension; BA11 bounded resource recovery.

A3 source/test record: `docs/A3-FSFD-IMPLEMENTATION.md`. Guest BA assertions are in `src/user/usertests/main.c`; host inode/cache/file-I/O/file-table regressions are under `src/fs/bench/`.

Static rename transaction accounting gives a seven-distinct-home-block upper bound. Cross-directory insertion at an indirect-map boundary uses three directory-content blocks, two parent inode-table blocks, one indirect-mapping block, and one bitmap block. Cross-directory replacement of an empty directory uses three directory-content blocks, three inode-table blocks, and one bitmap block. `OP_MAX_NUM_BLOCKS=10`; both the 1000- and 4096-filesystem-block layouts use one bitmap block. This source-level budget is separate from crash-recovery evidence and does not close untested rename boundary cases.

| Item | Evidence | Status |
|---|---|---|
| BA1, BA2, BA4–BA10 | exact extended QEMU `EXTENSION_IO/PATH/FS` and course markers | PASS for registered QEMU case set |
| BA3 | fsync/fdatasync regular-file behavior and synchronous commit path; VM shared-map flush/truncate hook pending | IN PROGRESS |
| BA6 crash injection | Exact candidate `5bffd4d`; `docs/logs/ba6-rename-crash-20261226-final/{rename,rename-file}/summary.json` and `rename-budget.json` | IN PROGRESS: every WAL write cut passed for cross-directory directory move (10 writes, 4 distinct home blocks) and regular-file replacement with a retained hard link (8 writes, 3 distinct home blocks); each cut recovered OLD/NEW and passed a third-boot postcheck. Indirect-boundary and empty-directory-overwrite crash cases remain open |
| BA11 | Host file-table exhaustion/concurrency, ENOSPC/reclaim/retry, guest EMFILE rollback; `a3-file-table.log`, `a3-file-io.log`, `a3-qemu.log` | PASS for tested cases |

## Bonus B — VM mapping

BB1 `mprotect`; BB2 `msync`; BB3 shared anonymous backing objects; BB4 per-process hole allocator; BB5 shared file dirty/coherence; BB6 `madvise(MADV_DONTNEED)`; BB7 VM/fault/page statistics; BB8 guard/NX/permission behavior.

Current exact-candidate evidence: `VM_BONUS: OK`, `EXTENSION_VM: OK`, `vm_page_allocation_experiment: OK` and `MSYNC_REBOOT: OK` in `docs/logs/final-verify/20261225T144353Z-quick/qemu-runs-1-cpu4-persistent0/run-01.{log,guest.log}`. QEMU metadata binds the image and run to commit `a49e258`; the run used 4 CPUs, fault injection and process probes. The same run printed both `MSYNC_REBOOT_STAGE ... result=PASS` markers after prepare/stop/reboot/check. This is a registered/quantitative subset; writeback-budget evidence and remaining rubric cases are still open.

Outstanding BB acceptance evidence confirmed against `spec.md`:

- The candidate adds versioned `os_stats_v2` (288-byte V1-prefix ABI) with `physical_page_allocations`, counting successful physical-frame allocations since boot, while preserving the 280-byte V1 snapshot. The current VM guest experiment measures a 64 MiB lazy reservation, sparse touches and fork/COW: `reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`.
- BB2 has same-boot `msync(MS_SYNC/MS_ASYNC)` behavior and boundary/flag checks plus a dedicated raw-image two-boot test. The guest writes a shared mapping, calls `msync(MS_SYNC)`, then blocks; the host kills QEMU before `munmap`/exit; the second boot checks the file bytes on the same private image. Exact candidate evidence appears in the QEMU log above.
- BB5 writeback is chunked to at most four data blocks per transaction, with current `OP_MAX_NUM_BLOCKS=10`. A dedicated worst-case distinct-block accounting test across bitmap/inode/indirect boundaries remains pending.

Accordingly BB1–BB8 remain `PARTIAL` until worst-case shared-writeback budget evidence and the remaining rubric/quantitative experiments have current evidence on the release commit.

## Bonus C — observability and tools

Versioned stats ABI, `getppid`, constrained `kill`, monotonic `nanosleep`, process/VM/FS/block snapshots, and real guest `ps`, `kill`, `sleep`, `free`, `vmstat`, `df`, `iostat`, `pwd`, `rm`, `touch`, `wc`, `mv`, `ln` tools.

The exact extended run reports `EXTENSION_TOOLS: OK`, and the `tools-commands` guest case executes the installed aliases and lifecycle commands. Process/Exec and ABI cases also pass in the same log. Full BC error/resource matrix remains open.

Other subsystem evidence tables are maintained by their owners. A3 logs are copied into `docs/logs/` only after the final rerun on the current source.
