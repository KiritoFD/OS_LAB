# LabFinal Bonus A/B/C Plan and Evidence

No Bonus item is marked complete until it has real guest behavior, boundary/error tests, resource/lifecycle tests, and a current log on the release commit.

## Bonus A — Unix filesystem

BA1 `pread64/pwrite64`; BA2 `ftruncate/truncate`; BA3 `fsync/fdatasync`; BA4 `getcwd`; BA5 `linkat`; BA6 atomic `renameat`; BA7 `statfs/fstatfs`; BA8 `O_SYNC/O_DSYNC`; BA9 `getdents64`; BA10 strengthened `*at`/FD extension; BA11 bounded resource recovery.

## Bonus B — VM mapping

BB1 `mprotect`; BB2 `msync`; BB3 shared anonymous backing objects; BB4 per-process hole allocator; BB5 shared file dirty/coherence; BB6 `madvise(MADV_DONTNEED)`; BB7 VM/fault/page statistics; BB8 guard/NX/permission behavior.

## Bonus C — observability and tools

Versioned stats ABI, `getppid`, constrained `kill`, monotonic `nanosleep`, process/VM/FS/block snapshots, and real guest `ps`, `kill`, `sleep`, `free`, `vmstat`, `df`, `iostat`, `pwd`, `rm`, `touch`, `wc`, `mv`, `ln` tools.

Evidence table will be populated per item after implementation and current QEMU verification.
