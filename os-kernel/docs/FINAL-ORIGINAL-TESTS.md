# Original Course Test Preservation Audit

Reference: upstream `rfieldsy/OS-26Fall-FDU` branch `final`, commit
`1715f9b9df06add448bc58c4ab37def818a3d296`. The following comparison was run
against the preserved main source snapshot (before parallel agent integration)
using `git show origin/final:<path>` and `cmp`/`diff` in WSL.

| Test source | Upstream SHA-256 | Current snapshot SHA-256 | Audit |
|---|---|---|---|
| `src/fs/test/cache_test.cpp` | `d2c5b9d3daed82436d2db73d600c7ee96e4f967321c624359bdfd283e5c6bc08` | same | byte-identical |
| `src/fs/test/inode_test.cpp` | `f32543010064afad49bbb40e03b7badd2b2d697433e4fd7c8966e44b47aaf154` | same | byte-identical |
| `src/test/user_proc_test.c` | `24a7d58584f3d0baa66861065fe346a0decde34d2f03d37d8c6de68cc2e586b0` | `7e035be501e6e3b662f5235d30f7d9b9a2754e20aceae434948311ba450c243b` | only bootstrap context TODO completed and read-only PTE set for COW; test loop/assertions retained |
| `src/user/usertests/main.c` | `3d01adaba76f561543c3a03691cd2717099d4f4c7feb756891cdd127f8c906b4` | `02b4e6676ccefb70d708639e600c9808ff4b90b3435f1e8de6bcb6fb2d2b0cd4` | original tests retained; FD/pipe families appended and invoked |
| `src/user/mmaptest/main.c` | `1ca875d54d49dcd58785520f69a91fa1082de5d1adb5d1df33eec28d84744db8` | `6122d842f9e6e77004ba65429e36d35df99a912aca93328d312e55d674960693` | original test functions retained; current diff consists of added cases and final newline |

The two byte-identical filesystem tests are the official `cache_test` 23-case
and `inode_test` 8-case suites. This audit is a preservation check, not a
current pass claim; all original tests still have to run in G01 on the final
release commit. Agent-added tests must remain additive and keep their own
case IDs and evidence.
