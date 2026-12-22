# Frozen upstream Final tests

The files below are byte-for-byte snapshots of the upstream Final branch at
`rfieldsy/OS-26Fall-FDU` commit `1715f9b9df06add448bc58c4ab37def818a3d296`.
Their raw hashes are fixed in `manifest.json`. They are kept outside `src/user/` so the course tests in this worktree remain
the submitted tests while their provenance stays auditable.

```text
src/user/usertests/main.c  upstream course test
src/user/mmaptest/main.c   upstream course test
src/user/CMakeLists.txt    upstream registration context
boot/CMakeLists.txt        upstream image registration context
```

Run the comparison without network access:

```bash
python3 docs/tools/compare_upstream.py
```

The command prints SHA-256 values and a unified diff for each changed file. A
local extension is expected to show a diff; deleting assertions or changing a
test's original failure behavior is not. `--check` returns non-zero when any
file differs, which is useful for a strict upstream-only audit.
