# Real-QEMU Performance A/B

Five alternating baseline/candidate pairs completed on QEMU 8.2.2, AArch64
`virt`, four Cortex-A72 CPUs, and the official image profile. Each guest ran the
existing built-in 2 MiB sequential disk read/write check. Raw host/guest
transcripts and per-run cycle counts are under `docs/logs/perf-qemu-ab-5pairs/`.

| Operation | Baseline median cycles | Candidate median cycles | Difference |
|---|---:|---:|---:|
| Sequential read | 186,429,660 | 175,414,757 | -5.91% |
| Sequential write | 1,263,877,834 | 1,208,079,885 | -4.41% |

The per-pair values vary substantially, especially for writes. This is a useful
smoke-level end-to-end measurement, not evidence that the complete filesystem
and VM performance gate passed. The required cold/hot-cache, FD, mapping,
concurrent append, truncate/rename/fsync, P50/P95 and broader representative
workload matrix remains open.
