# LabFinal Bonus A/B/C Plan and Evidence

No Bonus item is marked complete until it has real guest behavior, boundary/error tests, resource/lifecycle tests, and a current log on the release commit.

Current exact guest evidence is tied to release commit `dcd3094be4b622d9d1ad2b469e09ab05d0bcb426` in `docs/logs/release-20261222T220017Z-1e466a3/`. The registered extension families, including the tool aliases and 1000-iteration pressure case, all passed on the extended image. The complete rubric-level BA/BB/BC matrices, crash cuts and long-pressure requirements remain separate open gates.

## Bonus A — Unix filesystem

BA1 `pread64/pwrite64`; BA2 `ftruncate/truncate`; BA3 `fsync/fdatasync`; BA4 `getcwd`; BA5 `linkat`; BA6 atomic `renameat`; BA7 `statfs/fstatfs`; BA8 `O_SYNC/O_DSYNC`; BA9 `getdents64`; BA10 strengthened `*at`/FD extension; BA11 bounded resource recovery.

A3 source/test record: `docs/A3-FSFD-IMPLEMENTATION.md`. Guest BA assertions are in `src/user/usertests/main.c`; host inode/cache/file-I/O/file-table regressions are under `src/fs/bench/`.

| Item | Evidence | Status |
|---|---|---|
| BA1, BA2, BA4–BA10 | exact extended QEMU `EXTENSION_IO/PATH/FS` and course markers | PASS for registered QEMU case set |
| BA3 | fsync/fdatasync regular-file behavior and synchronous commit path; VM shared-map flush/truncate hook pending | IN PROGRESS |
| BA6 crash injection | Single-transaction rename; all-WAL-write-point crash harness pending | NOT RUN |
| BA11 | Host file-table exhaustion/concurrency, ENOSPC/reclaim/retry, guest EMFILE rollback; `a3-file-table.log`, `a3-file-io.log`, `a3-qemu.log` | PASS for tested cases |

## Bonus B — VM mapping

BB1 `mprotect`; BB2 `msync`; BB3 shared anonymous backing objects; BB4 per-process hole allocator; BB5 shared file dirty/coherence; BB6 `madvise(MADV_DONTNEED)`; BB7 VM/fault/page statistics; BB8 guard/NX/permission behavior.

Current registered VM evidence: `VM_BONUS: OK` and `EXTENSION_VM: OK` in the exact extended guest log. This is a registered-suite PASS, not a claim that every rubric experiment in BB1–BB8 has been independently repeated.

## Bonus C — observability and tools

Versioned stats ABI, `getppid`, constrained `kill`, monotonic `nanosleep`, process/VM/FS/block snapshots, and real guest `ps`, `kill`, `sleep`, `free`, `vmstat`, `df`, `iostat`, `pwd`, `rm`, `touch`, `wc`, `mv`, `ln` tools.

The exact extended run reports `EXTENSION_TOOLS: OK`, and the `tools-commands` guest case executes the installed aliases and lifecycle commands. Process/Exec and ABI cases also pass in the same log. Full BC error/resource matrix remains open.

Other subsystem evidence tables are maintained by their owners. A3 logs are copied into `docs/logs/` only after the final rerun on the current source.
