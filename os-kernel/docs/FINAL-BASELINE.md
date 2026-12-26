# LabFinal verification baseline

Recorded before verification-harness changes at commit
`c977f512574d1de302fe7aa0621a3bf1f3530551` on 2026-12-23. The baseline
build failure was reported before the harness work and is preserved as a
build diagnostic, not a test result.

## Repository and source baseline

| Item | Value |
|---|---|
| Worktree | `C:\Users\xy\.local\share\opencode\worktree\e6d989\final-verify` |
| Git state | clean, detached at `c977f512574d1de302fe7aa0621a3bf1f3530551` before harness changes |
| Repository baseline | `origin/main` at `1f40ee024d1fd931738b49de3d184711889c245f` |
| Upstream Final ref | `rfieldsy/OS-26Fall-FDU` `final` at `1715f9b9df06add448bc58c4ab37def818a3d296` |
| Host | Windows 11 host, WSL2 `ext4` distribution available |
| Native WSL tools | Python 3.12.3, QEMU AArch64, CMake, Ninja, GCC and Git available |
| Windows tools | Python 3.12.0, CMake, Ninja, Git and WSL available; QEMU is WSL-only |

The upstream Final source was fetched read-only with `git ls-remote`. A normal
checkout is not possible on the Windows worktree because the upstream contains
the Windows-reserved path `src/driver/aux.h`; the original user tests are
therefore captured by blob SHA in `docs/tools/upstream/` rather than copied by
checkout.

## Baseline commands and results

The complete command transcript is `docs/logs/final-baseline-c977f51.log`.

```text
git rev-parse HEAD
c977f512574d1de302fe7aa0621a3bf1f3530551

git status --short --branch
## HEAD (no branch)

py -3 scripts/audit.py
Required files checked: 239
First-party text files scanned for credentials: 447
Executable entry points checked: 35
Local documentation links checked: 0 broken
PASS: delivery audit

wsl.exe -d ext4 --exec bash -lc 'python3 --version; command -v qemu-system-aarch64; command -v cmake; command -v ninja; command -v gcc; command -v git'
Python 3.12.3
/usr/bin/qemu-system-aarch64
/usr/bin/cmake
/usr/bin/ninja
/usr/bin/gcc
/usr/bin/git

git ls-remote https://github.com/rfieldsy/OS-26Fall-FDU.git refs/heads/final
1715f9b9df06add448bc58c4ab37def818a3d296 refs/heads/final
```

The base has no bootable image result. M0 clean-image build is FAIL at
`sysproc.c` due to a musl `kill` declaration conflict. A separate dirty snapshot
also fails at `paging.c` because `shared_page_get` is used before its forward
declaration. The supplied originating logs are `docs/logs/m0-clean-image.log`
and `docs/logs/m0-dirty-build.log` in the main worktree; the isolated worktree
does not import or relabel them as local generated logs. The matching clean
build command is run and captured here as
`docs/logs/final-baseline-build-c977f51.log`. A later A5 quick-profile
verification snapshot independently reproduced the same `sysproc.c` failure
after compiling the AArch64 `finaltests` binary; see
`docs/logs/final-verify/20261222T180340Z-quick/`.

## Harness audit at baseline

| Area | Baseline condition | Gap closed by this work |
|---|---|---|
| Original tests | Current `usertests` and `mmaptest` contain local extensions, but no upstream blob snapshot or diff command | Immutable upstream snapshots plus comparison manifest/command |
| QEMU result checking | `qtests.py` checks output markers and kills QEMU; shell command exit status is not independently observed | Guest-side wait/status protocol and transcript verifier |
| Output safety | Prompt and substring checks can accept echo-only output; generic panic/error handling is incomplete | Case IDs, bounded command transcripts, fatal-output scan and negative tests |
| Image lifecycle | `repeat_final.py` reuses `build/boot/sd.img`; names are PID-based | Per-run copy by default, explicit persistent mode, before/after image hashes |
| CPU profiles | QEMU drivers hard-code `-smp 4` | Common 1/2/4 CPU profile option and recorded metadata |
| Extension families | No registered FD/Exec/Proc/VM/Pipe/FS/Console/Poll/Bonus family runner | Guest `finaltests` families and host profile drivers |
| Fault/resource/crash | Existing host Mock crash tests only; no unified profile or independent image driver | Profiled resource/fault/crash drivers with honest blocked results |
| Long pressure | Required 7200-second mixed guest FS/IPC/VM/tools run; not run per user request | `scripts/pressure_qemu.py` driver retained, but the release verifier rejects stress and G10 remains NOT RUN |
| Negative harness tests | None | Deterministic transcript and process/timeout negative self-tests |
| Coverage/evidence | `FINAL-COVERAGE.md` and `FINAL-VALIDATION.md` are placeholders | Machine-readable case registry, evidence metadata and generated status tables |

No kernel business logic is changed by the verification work. A small guest
test runner and its image registration are test infrastructure; unsupported
semantics are reported as failures/blocked cases instead of being made to pass.
Until the current source build failure is fixed by the kernel owners and a
real image is produced from this branch, QEMU-based Final/extension checks are
BLOCKED, not PASS. A separately rebuilt M1 integration image was used only for
the documented Lab2 failure reproduction.
