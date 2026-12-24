# A3 FS/FD implementation and evidence

## Scope

Worktree branch: `final/fs`. Shared ABI base cherry-picked from `c488eb8`; lock-order contract cherry-picked from `6798f9f`. ABI contribution is `fs_stats_fill(struct os_stats_v1 *)` in `fs/fs.c`, combining live open-file-object, inode, bitmap, cache, block-I/O and log-commit counters. The `fds_open_live` gauge counts allocated global `File`/OFD objects (not per-process descriptor aliases or mapping-held refs).

The preserved main dirty patch was inspected read-only. Its SHA-256 is `570b0676710cb9c7da6a918e2638a1b0ba68f9456fdea75a1158704445965f29` (matches `FINAL-WORKLOG.md`). Selected FS/FD semantics were incorporated: access mode retention in `F_GETFL`, mutable status flags in `F_SETFL`, `EBADF`/`ENOTDIR` dirfd checks, `EISDIR` directory writes, `O_CREAT|O_DIRECTORY` rejection, requested-event and one-count `ppoll` readiness, `POLLNVAL`, pipe readiness, `nfds==0`, and `MAP_FIXED_NOREPLACE`. Pipe/Console/COW hunks remained outside A3. No patch file was applied wholesale.

## Lock order and transaction behavior

| Path | Lock sequence | Blocking/checkpoint notes |
|---|---|---|
| regular `read`/`pread` | OFD → inode → cache block | User output range is checked before entry; inode lock is released after the copy. Positional calls preserve OFD offset. |
| regular `write`/`pwrite` | OFD (normal write only) → per-inode writer serializer → `begin_op` → inode → cache block | User input is copied before transaction/inode locks. The inode lock is released before `end_op`; append EOF selection is under inode lock. |
| `ftruncate`/`truncate`/`O_TRUNC` | OFD when descriptor-based → per-inode writer serializer → `begin_op` → inode → cache block | Every exit drops inode lock before `end_op`. Growth is sparse and reads zero; shrink clears the surviving partial-block tail and frees data/indirect/bitmap references in one transaction. |
| shared-map unmap | `begin_op` → inode → cache block | Does not acquire the per-inode writer serializer. Ordinary writes never wait for `begin_op` while holding the inode lock, removing the original inversion. |
| open/unlink/mkdir/mknod/link/rename | namespace sleep lock → `begin_op` → inode → cache block | Open reserves file object and FD before any create/truncate side effect. Rename moves/replaces names and link metadata under one transaction. |
| final file close | file-table spinlock (released) → `begin_op` → inode → cache block | The file-table lock is never held during inode put or log completion. |
| `end_op` | cache metadata spinlock briefly; released before checkpoint device writes and semaphore wait | Current `begin_op` is non-sleeping and does not reserve a global block budget. `cache_sync` enforces at most 10 distinct blocks per operation; checkpoint work runs outside the cache spinlock. |

The cycle that existed was writer `inode lock → begin_op` versus unmap `begin_op → inode lock`. Writer transaction begin now precedes inode acquisition. A writer may hold its OFD/per-inode serialization locks during `end_op`, but checkpoint code never acquires either lock. The native regression concurrently runs two positional writers and repeated truncate-to-zero/grow against the same inode; completion of all joins is the no-deadlock assertion. This does not model cache begin-op log-slot reservation because the current implementation does not block in `begin_op`.

## Implemented behavior

- D09: F_DUPFD and F_DUPFD_CLOEXEC reject a previously valid then closed fd with `EBADF`.
- D13: OFD access mode/status preserved, mutable flags serialized, `lseek` synchronized with shared-offset read/write and device/pipe seek errors.
- D14: open reserves `File` and FD before create or truncate; both reservations roll back on path/type failure. `pipe2` rolls back both endpoints and descriptor entries.
- D21/D22: write/append transaction order corrected; append across independent OFDs is serialized per inode; console device I/O runs without the inode lock.
- D26: inode/block allocation has a fallible user-facing path; writes return short count/`ENOSPC` without publishing length past successfully written bytes; full-disk test reclaims one block and succeeds afterward.
- BA1: pread/pwrite use explicit AArch64 64-bit offset, preserve OFD offset, return `ESPIPE` on non-seekable devices/pipes. Positional write deliberately follows POSIX behavior: `O_APPEND` does not relocate pwrite.
- BA2: truncate/ftruncate/O_TRUNC support shrink, sparse zero-filled growth, block reclaim, max inode size checks and partial-tail clearing.
- BA3: regular-file transactions checkpoint before write/truncate return, so fsync/fdatasync are fast validation calls under the course block-device model. VirtIO FLUSH is not exposed. Shared-map dirty-page sync still requires the VM-owner hook requested in the handoff; this item is not closed for mapped dirty pages.
- BA4: getcwd walks `..` and parent directory entries, including renamed cwd, root and deleted-cwd handling. Internal path workspace is bounded by the 2 KiB allocator object limit.
- BA5: linkat hard links regular/device inodes, updates nlink, rejects directory hard links and duplicate destinations, and preserves open-unlinked inode lifetime.
- BA6: renameat replacement and cross-parent directory moves update `..`/parent links in one transaction; rejects type mismatches, nonempty target directories, ancestor cycles and root move. Crash-point injection for the whole namespace transaction is not yet available.
- BA7: statfs/fstatfs report superblock totals and bitmap/inode free counts.
- BA8: O_SYNC/O_DSYNC are retained by OFD and F_SETFL; all regular-file write transactions already checkpoint synchronously before return.
- BA9: Linux dirent64 records use 8-byte alignment, skip empty slots, preserve directory offset, and return `EINVAL` for an undersized first record. The original raw directory-read interface remains intact.
- BA10/BA11: dirfd checks, directory type/mode errors, device stats, OFD lifetime and FD/inode/block rollback paths were strengthened. Resource exhaustion coverage is finite FD table and no-space/recovery.

## Baseline and verification

Initial worktree HEAD was detached at `c977f51`; branch `final/fs` was created before implementation commits. The initial C-drive build was used only to establish baseline and is not used for verification. WSL-native source/build/image live under `/tmp/os-lab-final-fs`; the QEMU raw image is private to this worktree.

Baseline host result before changes: official cache Mock 23/23, inode Mock 8/8, file I/O regression OK and 65,536-slot file-table exhaustion/concurrency test OK. Baseline AArch64 build reproduced an unrelated existing `sysproc.c` collision between the kernel’s one-argument `kill` and musl `kill(pid_t,int)`.

Current evidence is recorded after the latest final run:

| Command/test | Result | Raw output |
|---|---|---|
| host `file_io_test` (pwrite, truncate, ENOSPC recovery, write/truncate concurrency, actual FS stats totals) | PASS | `docs/logs/a3-file-io.log` (`file_io_test: OK`) |
| official cache Mock | PASS, 23/23 | `docs/logs/a3-cache.log` |
| official inode Mock | PASS, 8/8 | `docs/logs/a3-inode.log` |
| file-table exhaustion/concurrency | PASS, 65,536 slots and 40,000 concurrent alloc/close operations | `docs/logs/a3-file-table.log` |
| AArch64 image build | PASS with temporary `/tmp`-only `kill` prototype rename in `sysproc.c`; image SHA-256 `dea8193f5e23cea1d4f794f38f76424b9c0bbf6c53790355e483007ace095d05` | `docs/logs/a3-build.log` |
| QEMU `qtests.py`, including BA assertions and `FILESYSTEM_BONUS: OK` | PASS; guest log SHA-256 `b0b97fb4f14885455f49f5f54f0c5b2ec8ddbe7fdb30b99b9ad506f78ade545f` | `docs/logs/a3-qemu.log` |

The temporary WSL-native QEMU build used a local-only macro rename around the unrelated `sysproc.c`/musl `kill` prototype collision. That edit is not in this worktree. The final guest run was performed after the sysfile/sysfs split, current BA usertest source, current branch FS/syscall source, and private `/tmp` image were copied and rebuilt.

## VM syscall split and remaining integration risk

`mmap`/`munmap` wrappers are isolated in `src/kernel/sysvm.c`; `sysfile.c` retains core FD/IPC/poll syscalls and `sysfs_bonus.c` holds filesystem namespace/bonus syscalls. Neither `sysfile.c` nor `sysfs_bonus.c` defines a VM wrapper. This leaves A1’s mprotect/msync/madvise integration in the VM-owned translation unit without duplicate definitions.

Shared-file integration now uses VM-owned hooks in `paging.c`: `shared_page_sync_inode(Inode *)`, `shared_page_sync_inode_locked(Inode *, usize limit)`, and `shared_page_truncate(Inode *, usize old_size, usize new_size)`. `fsync`/`fdatasync` visit inode-wide shared aliases; truncate routes serialize with the inode writer lock, sync retained dirty bytes, then clear cache bytes that must stay zero. Cache-miss publication and ordinary file writes use the same inode writer serializer. File extension clears cached gaps between the prior EOF and the new write, preventing stale mapped bytes from resurfacing.

The focused guest regression passes shared alias shrink/regrow through `ftruncate`, `O_TRUNC`, and path `truncate`; cross-process fsync with the mapper as a child; full-disk `ENOSPC` from fsync/msync/munmap followed by retry; resident whole-page-after-EOF faulting after shrink; and repeated fsync without a second dirty-page commit. Exact-head evidence is `docs/logs/fs-e461ae5-20261224T085927Z/guest.log`. Inode-slot reuse, guest crash cuts, and release-scale gates remain open; they are not implied by these cases.

`OS_LAB_FAULT_INJECTION=ON` exposes a one-shot allocator failpoint only in test builds. The four-core extension run verifies deterministic VMA split failure atomicity and selected object/page allocation failures across pipe2, fork, Exec, cache reclaim, and shared-file faults. Cache allocation retries through an evictable block; allocation failure when every cache block is held remains outside this matrix.

`pipe2` preflights two free process descriptors before allocating pipe/file objects. The full-table guest checks `EMFILE`, unchanged output values, no truncation side effect, and recovery with one and then all slots freed. Full-disk testing also caught an inode-write cleanup double release: an indirect mapping failure released a retained cache block locally and again in the common exit. The local release is removed so the common cleanup is the single owner. The complete four-core extended guest run, including both FD tests and the ENOSPC writeback retry, passes at `docs/logs/d14-closed-20261223T110856Z/guest.log`.

The shared-page registry now records each alias as `(pgdir, va)`. Fork, unmap, discard, exit and `madvise` remove the matching alias; truncate shrink zeroes the partial final page and invalidates every resident alias whose page starts at or beyond the rounded new EOF, followed by TLB invalidation. `mmaptest` verifies a forked resident second page faults after truncation while the parent can still unmap cleanly.
