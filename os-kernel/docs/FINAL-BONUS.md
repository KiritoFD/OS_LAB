# LabFinal Bonus A/B/C Plan and Evidence

No Bonus item is marked complete until it has real guest behavior, boundary/error tests, resource/lifecycle tests, and a current log on the release commit.

The current implementation candidate is `bf6d31a` on `final/complete`, based on the isolated integration and release-hardening work. The stopped `aad717e` release evidence and focused follow-ups are recorded separately below. Per user instruction, pressure tests (including the short pressure family) remain NOT RUN; CPU2/CPU4 and 30/10 release-scale matrices are incomplete.

## Bonus A — Unix filesystem

BA1 `pread64/pwrite64`; BA2 `ftruncate/truncate`; BA3 `fsync/fdatasync`; BA4 `getcwd`; BA5 `linkat`; BA6 atomic `renameat`; BA7 `statfs/fstatfs`; BA8 `O_SYNC/O_DSYNC`; BA9 `getdents64`; BA10 strengthened `*at`/FD extension; BA11 bounded resource recovery.

A3 source/test record: `docs/A3-FSFD-IMPLEMENTATION.md`. Guest BA assertions are in `src/user/usertests/main.c`; host inode/cache/file-I/O/file-table regressions are under `src/fs/bench/`.

Static rename transaction accounting gives a seven-distinct-home-block upper bound. Cross-directory insertion at an indirect-map boundary uses three directory-content blocks, two parent inode-table blocks, one indirect-mapping block, and one bitmap block. Cross-directory replacement of an empty directory uses three directory-content blocks, three inode-table blocks, and one bitmap block. `OP_MAX_NUM_BLOCKS=10`; both the 1000- and 4096-filesystem-block layouts use one bitmap block. This source-level budget is separate from crash-recovery evidence and does not close untested rename boundary cases.

| Item | Evidence | Status |
|---|---|---|
| BA1, BA2, BA4–BA10 | exact extended QEMU `EXTENSION_IO/PATH/FS` plus `piotest`/`dirtest` focused guest matrix | PASS for focused current continuation; raw output `docs/logs/bonus-a-guest-tests.log` |
| BA3 | `fsync/fdatasync` sync the shared-page registry and commit through the teaching block-device model; registered `fs-shared-fsync-inode` and `fs-shared-fsync-enospc` cases | PASS for registered cases; broad release rerun pending |
| BA6 crash injection | `docs/logs/final-verify/20261226T064246Z-release/guest*-crash-cuts/` | PASS for tested shapes on exact `aad717e`: directory move 10/4, file replacement 8/3, indirect-boundary insertion 14/6, empty-directory overwrite 12/5, and namespace create/unlink/link/truncate 6/8/6/6 writes with 2/3/2/2 distinct home blocks; all budgets are below 10 |
| BA11 | Host file-table exhaustion/concurrency, ENOSPC/reclaim/retry, guest EMFILE rollback; `a3-file-table.log`, `a3-file-io.log`, `a3-qemu.log` | PASS for tested cases; joint stress matrix pending |

## Bonus B — VM mapping

BB1 `mprotect`; BB2 `msync`; BB3 shared anonymous backing objects; BB4 per-process hole allocator; BB5 shared file dirty/coherence; BB6 `madvise(MADV_DONTNEED)`; BB7 VM/fault/page statistics; BB8 guard/NX/permission behavior.

Historical exact-candidate evidence: `a49e258` passed `VM_BONUS`, `EXTENSION_VM`, V2 stats, the allocation experiment and the two-boot `MSYNC_REBOOT` check in `docs/logs/final-verify/20261225T144353Z-quick/`. Exact `aad717e` CPU1 registered VM suite and Host Mock shared-writeback budget test pass once. CPU2 was interrupted; remaining shared-alias/error lifecycle cases remain open.

Outstanding BB acceptance evidence confirmed against `spec.md`:

- Versioned `os_stats_v2` (288-byte V1-prefix ABI) appends `physical_page_allocations` while preserving the 280-byte V1 snapshot. Historical candidate `a49e258` measured a 64 MiB lazy reservation, sparse touches and fork/COW as `reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=4 fork_cow_workload_alloc=13`. The focused current continuation run measured `reserve=16384 pages untouched_alloc=0 sparse_touch_alloc=5 fork_cow_workload_alloc=13` in `docs/logs/final-complete-functional-check.log`.
- BB2 has same-boot `msync(MS_SYNC/MS_ASYNC)` behavior and boundary/flag checks plus a dedicated raw-image two-boot test. The guest writes a shared mapping, calls `msync(MS_SYNC)`, then blocks; the host kills QEMU before `munmap`/exit; the second boot checks the file bytes on the same private image. Exact candidate evidence appears in the QEMU log above.
- BB5 writeback is chunked to at most four data blocks per transaction, with current `OP_MAX_NUM_BLOCKS=10`. The exact `aad717e` Host Mock `inode_write_test` captures the committed log header and verifies a four-data-block transaction uses exactly 7 distinct blocks (four data, indirect, bitmap and inode-table). Its release log is `docs/logs/final-verify/20261226T064246Z-release/host-shared-writeback-budget.log`; the complete shared-alias/error lifecycle matrix remains open.

BB1–BB8 have implementations and registered guest cases, but remain `PARTIAL`
until the full current-source rubric/error matrix and quantitative experiments
are covered.

## Bonus C — observability and tools

Versioned stats ABI, `getppid`, constrained `kill`, monotonic `nanosleep`, process/VM/FS/block snapshots, and real guest `ps`, `kill`, `sleep`, `free`, `vmstat`, `df`, `iostat`, `pwd`, `rm`, `touch`, `wc`, `mv`, `ln` tools.

The `tools-commands` guest case passes on the current continuation. It rejects
out-of-range PID/signal arguments before narrowing to the kernel ABI. `pwd` now
uses the non-mutating `getcwd` syscall; a focused nested-cwd probe printed
`/pwd-check`. Exact guest output records real `ps`, `free`, `vmstat`, `df`,
`iostat`, process-control and filesystem-tool behavior in
`docs/logs/final-complete-functional-check.log`. The full BC error/resource
matrix and release-scale repeat gates remain open.

Other subsystem evidence tables are maintained by their owners. A3 logs are copied into `docs/logs/` only after the final rerun on the current source.
