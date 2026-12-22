# Original test preservation and A5 extension reuse

## Frozen upstream tests

The four source snapshots under `docs/tools/upstream/final/` come from Final
commit `1715f9b9df06add448bc58c4ab37def818a3d296`. Their raw SHA-256 values are
in `docs/tools/upstream/manifest.json`. Run
`python3 docs/tools/compare_upstream.py` for normalized source diffs and
`--check` for a strict byte-equivalent audit. CRLF versus LF is normalized for
the diff itself; both raw hashes and normalized equality are reported.

The extension branch's `usertests/main.c` and `mmaptest/main.c` are not edited
by A5. Existing course additions (including `dup3`, `*at`, shared mapping,
heap, and syscall-output COW cases) remain in place and still run through the
original program names. A5 adds `finaltests` as a separate executable and
registers it in CMake and the image list. It does not replace official tests or
make an upstream assertion conditional.

## Dirty patch review

The preserved main-worktree patch was read from
`C:\Users\xy\AppData\Local\Temp\opencode\os-lab-final-main-dirty.patch`.
It contains one direct user-test hunk (the end of `usertests/main.c`) and
kernel implementation hunks in `pipe.c`, paging/syscall, and `sysfile.c`.

| Preserved behavior | Independent A5 case | Added strength |
|---|---|---|
| Empty nonblocking read returns EAGAIN | `pipe-nonblock-empty` | Keeps the nonblocking endpoint and checks exact errno. |
| Full nonblocking write returns EAGAIN | `pipe-nonblock-full` | Fills the declared 512-byte buffer by repeated writes, then checks no extra write succeeds and all bytes drain. |
| Write with no reader returns EPIPE | `pipe-epipe` | Checks exact errno after closing the only read endpoint. |
| Concurrent small writes are atomic | `pipe-atomic-small` | Starts two guest children with 480 bytes already buffered, checks each child via wait status, reads exactly 128 bytes despite legal short reads, and validates two contiguous 64-byte records. |
| `MAP_FIXED_NOREPLACE`, ppoll, dirfd checks, user-page resolution and error returns | Not copied from the patch as tests | These are implementation hunks; their observable behaviors remain owner tests/integration requirements. A5 does not move implementation code into the test runner. |

No saved usertest hunk was applied to the official test source. The four Pipe
behaviors are represented as new, independently named guest cases. The VM
implementation work is required to expose `vm_bonus_test: OK` from `mmaptest`;
the QEMU harness now requires that exact marker and a normal completion of the
entire guest command before it reports `MMAPTEST: OK`.

## Frozen Bonus C ABI layout

`src/user/finaltests/main.c` includes the shared `common/os_stats.h` and has
compile-time AArch64 assertions for `sizeof(os_stats_v1)==280`,
`sizeof(os_proc_info_v1)==32`, and representative field offsets. The guest
`abi-layout` case checks the runtime `version`/`size` values. The code compiled
for AArch64 in the quick-profile evidence; the guest assertion is still
unverified until a bootable image and QEMU run exist.
