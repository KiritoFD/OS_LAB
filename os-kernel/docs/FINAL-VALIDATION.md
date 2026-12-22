# LabFinal G00–G11 Validation Record

This file is intentionally initialized with no PASS claims. Each gate will be filled only after running its command against the final integration commit and preserving the raw log, environment, image hash, CPU profile and exit status.

M0 baseline notes: both the preserved dirty main snapshot (`m0-dirty-build.log`) and the clean integration worktree (`m0-clean-image.log`) currently fail compilation before G00 can start. The first has a missing `shared_page_get` forward declaration; the clean tracked tree has a `kill()` declaration conflict from `<sys/wait.h>`. `m0-clean-libc.log` confirms libc built successfully. These are baseline FAIL/diagnostics, not release-gate results.

M0 interface smoke: `docs/logs/m0-os-stats-abi.log` is a current AArch64 compiler check proving `os_stats_v1` is 280 bytes and `os_proc_info_v1` is 32 bytes with `-Wall -Wextra -Werror`.

| Gate | Command/profile | Commit | Log | Result |
|---|---|---|---|---|
| G00 | source audit + clean build | pending | pending | NOT RUN |
| G01 | Lab0–Lab6 official serial gates | pending | pending | NOT RUN |
| G02 | Final official QEMU suite | pending | pending | NOT RUN |
| G03 | D01–D28 + extension matrix | pending | pending | NOT RUN |
| G04 | BA/BB/BC QEMU suites | pending | pending | NOT RUN |
| G05 | fault injection/resource/concurrency | pending | pending | NOT RUN |
| G06 | crash/recovery independent images | pending | pending | NOT RUN |
| G07 | 1/2/4 CPU profiles | pending | pending | NOT RUN |
| G08 | 30 Final + 10 image reuse | pending | pending | NOT RUN |
| G09 | performance A/B | pending | pending | NOT RUN |
| G10 | 2-hour mixed guest pressure | pending | pending | NOT RUN |
| G11 | fresh clone/release artifact/PDF | pending | pending | NOT RUN |
