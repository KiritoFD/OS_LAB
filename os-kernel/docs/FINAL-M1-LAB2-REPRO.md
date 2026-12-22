# M1 Lab2 gate reproduction

## Result

The M1 Lab2 gate was reproduced with a fresh, private WSL-native image built
from a copy of the retained integration source at
`/tmp/os-lab-final-integration/os-kernel`. Source was copied to
`/tmp/os-lab-final-verify/m1-lab2-rebuilt-424388f5cfc745c48b6e0021b5f43003/source`;
the image was built at that copy's `build/boot/sd.img`, not the retained
integration image. The only copied A5 change was the timing/raw-capture
instrumentation in `docs/tools/lab_gates.py`.

The guest printed `proc_test_1`, `proc 1 exit`, and `proc 2 exit`, then made no
further serial progress for the 300-second driver deadline. At the deadline,
QEMU was still alive, serial had not reached EOF, and there was no `PANIC` or
`FAIL:` output. The driver then killed QEMU during cleanup. Thus the reproduced
gate is a real guest noncompletion/stall from the harness's perspective, not a
QEMU process exit or a marker-parser-only false positive. This capture does
not establish a root cause.

## Exact commands

Source copy, build, and gate all ran under WSL2 `ext4` storage (no build or
QEMU ran on `/mnt/c`):

```bash
tar --exclude='./.git' --exclude='./build' --exclude='./bcfg' \
  --exclude='./sd.img' --exclude='./musl/config.mak' \
  --exclude='./musl/dist' --exclude='./musl/lib' --exclude='./musl/obj' \
  --exclude='./src/fs/test/build' \
  -C /tmp/os-lab-final-integration/os-kernel -cf - . |
  tar -C /tmp/os-lab-final-verify/m1-lab2-rebuilt-424388f5cfc745c48b6e0021b5f43003/source -xf -
scripts/build.sh
python3 docs/tools/lab_gates.py --gate 2 --runs 1 --timeout 300 \
  --evidence-prefix /tmp/os-lab-final-verify/m1-lab2-rebuilt-424388f5cfc745c48b6e0021b5f43003/capture/lab2-run1
```

The build succeeded and generated a private image with SHA-256
`5e5944a6a4e66cf574d86d3a67844c496201bf7800c02cbe836b2d37c32e7b25`. The gate
driver returned exit 1 because `proc_test PASS` was missing.

## Timing and raw evidence

| Observation | Value |
|---|---:|
| Start UTC | `2026-12-22T18:27:21.833625+00:00` |
| Driver deadline | 300.0 s |
| Elapsed | 300.168 s |
| Last serial byte observed | 0.071621 s after start |
| Serial silent at stop | 300.096653 s |
| QEMU alive at stop | yes |
| QEMU exit before cleanup | none |
| Serial EOF / read error | no / no |
| QEMU exit after driver cleanup | `-9` (driver kill) |
| Captured raw serial size | 130 bytes |
| Captured raw serial SHA-256 | `3ab3dabef6d4eb8c7f739982efa8ba18595fcee524d88da717f3670a0bfdabf0` |

The branch evidence directory is
`docs/logs/final-verify/m1-lab2-rebuilt-424388f5cfc745c48b6e0021b5f43003/`:

- `serial.raw.bin` — byte-for-byte PTY capture
- `serial.log` — normalized readable transcript
- `driver.meta.json` — QEMU command, image hashes, timeout, timing and stop reason
- `image-build.log`, `image.sha256`, `source.meta` — private build and source provenance

## Comparison and separate build blocker

The repository's historical `docs/logs/lab2-gate-run1.log` contains all ten
`proc N exit` messages and `proc_test PASS`. It is a successful historical
comparison only; it is not asserted to be the same source/image as this M1
reproduction.

The M1 source hashes for `src/test/proc_test.c`, `src/kernel/proc.c`,
`src/kernel/sched.c`, and `src/kernel/paging.c` match the corresponding files
in this verification branch (recorded in `source.meta` and confirmed with
SHA-256). Therefore the official test driver and these core files are the
same between the compared worktree and the reproduction, while the historical
image/run provenance is not fully captured here. This comparison does not
identify a cause and is not treated as a controlled kernel A/B.

A separate attempt to build the later main snapshot at `7ba58fd4` with its
dirty tracked changes failed before QEMU in `paging.c`: `shared_page_get` was
called before a declaration. That full build diagnostic is preserved under
`docs/logs/final-verify/m1-current-source-build-fail/`. It is not mixed into the
M1 gate serial result and does not explain the stall.
