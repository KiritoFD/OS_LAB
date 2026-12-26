#!/usr/bin/env python3
"""Read-only competition delivery audit; never prints matched secret values."""
from pathlib import Path
import os
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
REQUIRED = [
    "README.md", "CMakeLists.txt", "LICENSE", "Dockerfile", ".gitattributes",
    "docs/DESIGN.md", "docs/HANDOVER.md", "docs/tools/README.md",
    "docs/optimization-01-baseline.md", "docs/optimization-02-cache-index.md",
    "docs/optimization-03-allocation-hint.md", "docs/optimization-04-directory-scan.md",
    "docs/optimization-05-inode-allocation.md",
    "docs/optimization-06-cache-handoff.md",
    "docs/optimization-07-inode-index.md",
    "docs/optimization-08-inode-alloc-scan.md",
    "docs/optimization-09-bitmap-word-scan.md",
    "docs/optimization-10-inode-write-sync.md",
    "docs/optimization-11-file-io-chunking.md",
    "docs/optimization-12-inode-clear-batch.md",
    "docs/optimization-13-inode-map-retention.md",
    "docs/optimization-14-cache-object-pool.md",
    "docs/optimization-15-directory-map-retention.md",
    "docs/optimization-16-file-table-freelist.md",
    "docs/optimization-17-directory-name-compare.md",
    "docs/optimization-18-spinlock-atomic-acquire.md",
    "docs/optimization-19-directory-name-length.md",
    "docs/optimization-20-slab-selector-clz.md",
    "scripts/slab_selector_ab.py", "scripts/slab_selector_analyze.py",
    "src/kernel/slab_select.h", "src/test/slab_select_test.c",
    "docs/reliability-final-races.md",
    "scripts/setup-wsl.sh", "scripts/build.sh", "scripts/run.sh", "scripts/verify.sh",
    "docs/tools/repeat_final.py",
    "docs/FINAL-BASELINE.md", "docs/FINAL-M1-LAB2-REPRO.md",
    "docs/tools/compare_upstream.py",
    "docs/tools/qtest_protocol.py", "docs/tools/qtest_harness_selftest.py",
    "docs/tools/image_capacity_test.py",
    "docs/tools/verify_mock_evidence.py",
    "docs/tools/final-test-cases.json", "docs/tools/upstream/README.md",
    "docs/logs/final-verify/image-capacity-tests.log",
    "docs/logs/final-verify/fresh-clone-host.log",
    *[f"docs/logs/final-verify/binary-image-capacity/{name}"
      for name in ("run.meta", "configure.log", "libc.log", "user-bin.log",
                   "official-capacity.log", "extended-capacity.log")],
    *[f"docs/logs/final-verify/20261222T190916Z-quick/{name}"
      for name in ("run.meta", "delivery-audit.log", "upstream-compare.log",
                   "harness-negative.log", "image-capacity.log",
                   "coverage-registry.log", "extended-configure.log",
                   "extended-libc.log", "extended-image.log", "qemu-blocked.log")],
    *[f"docs/logs/final-verify/current-extension-build-final/{name}"
      for name in ("run.meta", "audit.log", "upstream.log", "harness.log",
                   "capacity.log", "configure.log", "libc.log", "finaltests.log",
                   "finaltests-latest.log", "logs.sha256")],
    "docs/tools/upstream/final/src/user/usertests/main.c",
    "docs/tools/upstream/final/src/user/mmaptest/main.c",
    "docs/tools/upstream/final/src/user/CMakeLists.txt",
    "docs/tools/upstream/final/boot/CMakeLists.txt",
    "docs/tools/upstream/manifest.json", "docs/FINAL-TEST-PRESERVATION.md",
    "src/user/finaltests/main.c", "scripts/verify-final.sh",
    "scripts/pressure_qemu.py",
    "docs/logs/final-baseline-c977f51.log",
    "docs/logs/final-baseline-build-c977f51.log",
    "docs/logs/final-verify/image-capacity-tests.log",
    *[f"docs/logs/final-verify/host-mock-base/{name}"
      for name in ("run.meta", "configure.log", "build.log", "cache_test.log",
                   "inode_test.log", "cache_crash_test.log", "mock-verification.log",
                   "logs.sha256")],
    *[f"docs/logs/final-verify/m1-lab2-rebuilt-424388f5cfc745c48b6e0021b5f43003/{name}"
      for name in ("source.meta", "image-build.log", "image.sha256", "serial.log",
                   "serial.raw.bin", "driver.meta.json")],
    "src/main.c", "src/start.S", "src/linker.ld", "boot/generate-image.py",
    "src/fs/cache.c", "src/fs/cache.h", "src/fs/bench/cache_bench.cpp",
    "src/fs/bench/cache_crash_test.cpp", "src/fs/bench/cache_alloc_bench.cpp",
    "src/fs/bench/cache_alloc_scan_bench.cpp",
    "src/fs/bench/cache_alloc_test.cpp", "src/fs/bench/cache_handoff_test.cpp",
    "src/fs/bench/cache_pool_test.cpp",
    "src/fs/bench/inode_lookup_bench.cpp", "src/fs/bench/inode_lookup_test.cpp",
    "src/fs/bench/inode_directory_bench.cpp", "src/fs/bench/inode_directory_test.cpp",
    "src/fs/bench/inode_alloc_bench.cpp", "src/fs/bench/inode_alloc_test.cpp",
    "src/fs/bench/inode_index_bench.cpp", "src/fs/bench/inode_index_test.cpp",
    "src/fs/bench/inode_write_bench.cpp", "src/fs/bench/inode_write_test.cpp",
    "src/fs/bench/inode_clear_bench.cpp", "src/fs/bench/inode_clear_test.cpp",
    "src/fs/bench/inode_map_bench.cpp", "src/fs/bench/inode_map_test.cpp",
    "src/fs/bench/file_io_test.cpp",
    "src/fs/bench/file_table_test.cpp", "src/fs/bench/file_table_bench.cpp",
    "src/fs/bench/file_table_stubs.cpp",
    "src/common/spinlock.c", "src/common/spinlock.h",
    "src/fs/bench/spinlock_test.cpp", "src/fs/bench/spinlock_native_shim.h",
    "scripts/spinlock_build.sh", "scripts/spinlock_repeat.sh",
    "scripts/spinlock_ab.sh", "scripts/spinlock_analyze.py",
    "scripts/inode_index_ab.sh", "scripts/inode_alloc_scan_ab.sh",
    "scripts/cache_alloc_scan_ab.sh", "scripts/cache_alloc_scan_repeat.sh",
    "scripts/inode_write_ab.sh", "scripts/inode_write_repeat.sh",
    "scripts/inode_clear_ab.sh", "scripts/inode_clear_repeat.sh",
    "scripts/inode_map_ab.sh", "scripts/inode_map_repeat.sh",
    "scripts/cache_pool_ab.sh", "scripts/cache_pool_repeat.sh",
    "scripts/cache_pool_ubsan.sh", "scripts/cache_pool_analyze.py",
    "scripts/inode_directory_ab.sh", "scripts/inode_directory_repeat.sh",
    "scripts/inode_directory_ubsan.sh", "scripts/inode_directory_analyze.py",
    "scripts/file_table_ab.sh", "scripts/file_table_repeat.sh",
    "scripts/file_table_ubsan.sh", "scripts/file_table_analyze.py",
    "scripts/file_io_repeat.sh",
    "musl/Makefile", "musl/COPYRIGHT",
    "boot/COPYING.linux", "boot/LICENCE.broadcom",
]
REQUIRED += [f"docs/24300240055-lab{i}.md" for i in range(7)]
REQUIRED += ["docs/24300240055-final.md", "docs/logs/optimization-ab.log",
             "docs/logs/optimization-alloc-ab.log", "docs/logs/cache-alloc-test.log",
             "docs/logs/optimization-cache-results.log", "docs/logs/lab5-cache-test.log",
             "docs/logs/lab6-inode-test.log", "docs/logs/cache-crash-injection.log",
             "docs/logs/inode-lookup-test.log", "docs/logs/inode-lookup-ubsan.log",
             "docs/logs/optimization-inode-ab.log",
             "docs/logs/optimization-inode-results.log",
             "docs/logs/inode-alloc-test.log", "docs/logs/inode-alloc-repeat.log",
             "docs/logs/inode-alloc-ubsan.log", "docs/logs/inode-alloc-ab.log",
             "docs/logs/inode-official-test.log", "docs/logs/inode-full-gate-final.log",
             "docs/logs/verify-all-directory-scan.log",
             "docs/logs/cache-handoff-test.log", "docs/logs/cache-handoff-repeat.log",
             "docs/logs/cache-lock-ubsan.log", "docs/logs/cache-lock-ab.log",
             "docs/logs/cache-full-gate-final.log",
             "docs/logs/inode-index-test.log", "docs/logs/inode-index-repeat.log",
             "docs/logs/inode-index-ubsan.log", "docs/logs/inode-index-ab.log",
             "docs/logs/inode-index-full-gate-final.log",
             "docs/logs/inode-alloc-scan-repeat.log",
             "docs/logs/inode-alloc-scan-ubsan.log",
             "docs/logs/inode-alloc-scan-ab.log",
             "docs/logs/inode-alloc-scan-full-gate.log",
             "docs/logs/cache-alloc-scan-ab-initial.log",
             "docs/logs/cache-alloc-scan-ab.log",
             "docs/logs/cache-alloc-scan-repeat.log",
             "docs/logs/cache-alloc-scan-ubsan.log",
             "docs/logs/cache-alloc-scan-results.log",
             "docs/logs/cache-alloc-scan-full-gate.log",
             "docs/logs/inode-write-test.log",
             "docs/logs/inode-write-repeat.log",
             "docs/logs/inode-write-ubsan.log",
             "docs/logs/inode-write-ab.log",
             "docs/logs/inode-write-results.log",
             "docs/logs/inode-write-full-gate.log",
             "docs/logs/file-io-baseline-failure.log",
             "docs/logs/file-io-test.log",
             "docs/logs/file-io-repeat.log",
             "docs/logs/file-io-ubsan.log",
             "docs/logs/file-io-full-gate.log",
             "docs/logs/inode-clear-baseline-test.log",
             "docs/logs/inode-clear-baseline-bench.log",
             "docs/logs/inode-clear-test.log",
             "docs/logs/inode-clear-repeat.log",
             "docs/logs/inode-clear-ubsan.log",
             "docs/logs/inode-clear-ab.log",
             "docs/logs/inode-clear-results.log",
             "docs/logs/inode-clear-full-gate.log",
             "docs/logs/inode-map-test.log",
             "docs/logs/inode-map-repeat.log",
             "docs/logs/inode-map-ubsan.log",
             "docs/logs/inode-map-ab.log",
             "docs/logs/inode-map-baseline-bench.log",
             "docs/logs/inode-map-optimized-bench.log",
             "docs/logs/inode-map-results.log",
             "docs/logs/inode-map-full-gate.log",
             "docs/logs/cache-pool-test.log",
             "docs/logs/cache-pool-repeat.log",
             "docs/logs/cache-pool-ubsan.log",
             "docs/logs/cache-pool-official-cache-test.log",
             "docs/logs/cache-pool-ab-sanitized.log",
             "docs/logs/cache-pool-ab-sanitized-summary.log",
             "docs/logs/cache-pool-ab.log",
             "docs/logs/cache-pool-ab-summary.log",
             "docs/logs/cache-pool-full-gate.log",
             "docs/logs/inode-directory-test.log",
             "docs/logs/inode-directory-repeat.log",
             "docs/logs/inode-directory-ubsan.log",
             "docs/logs/inode-directory-ab.log",
             "docs/logs/inode-directory-ab-summary.log",
             "docs/logs/inode-directory-results.log",
             "docs/logs/inode-directory-full-gate.log",
             "docs/logs/file-table-baseline-test.log",
             "docs/logs/file-table-test.log",
             "docs/logs/file-table-repeat.log",
             "docs/logs/file-table-ubsan.log",
             "docs/logs/file-table-ab.log",
             "docs/logs/file-table-ab-summary.log",
             "docs/logs/file-table-results.log",
             "docs/logs/file-table-full-gate.log",
             "docs/logs/inode-directory-name-ab.log",
             "docs/logs/inode-directory-name-ab-summary.log",
             "docs/logs/inode-directory-name-repeat.log",
             "docs/logs/inode-directory-name-ubsan.log",
             "docs/logs/inode-directory-name-full-gate.log",
             "docs/logs/inode-directory-name-length-ab.log",
             "docs/logs/inode-directory-name-length-ab-summary.log",
             "docs/logs/inode-directory-name-length-baseline-repeat.log",
             "docs/logs/inode-directory-name-length-candidate-repeat.log",
             "docs/logs/inode-directory-name-length-test.log",
             "docs/logs/inode-directory-name-length-full-gate.log",
             "docs/logs/slab-selector-ab-summary.log",
             "docs/logs/slab-selector-final-gate.log",
             "docs/logs/slab-selector-full-gate.log",
             *[f"docs/logs/slab-selector-round-{round_no}-{variant}.log"
               for round_no in range(1, 6) for variant in ("loop", "clz")],
             "docs/logs/spinlock-test.log",
             "docs/logs/spinlock-baseline-repeat.log",
             "docs/logs/spinlock-repeat.log",
             "docs/logs/spinlock-ab.log",
             "docs/logs/spinlock-ab-summary.log",
             "docs/logs/spinlock-asm.log",
             "docs/logs/spinlock-full-gate.log",
             "docs/logs/final-repeat-summary.log",
             "docs/logs/final-virtio-race-evidence.log",
             "docs/logs/final-uart-race-evidence.log",
             "docs/logs/final-qtests-output.log", "docs/logs/final-regression-native.log",
             "docs/logs/final-regression-summary.log",
             "docs/assets/final-filesystem-smoke.png"]

errors = []
for name in REQUIRED:
    if not (ROOT / name).is_file():
        errors.append(f"missing required file: {name}")

# A clean Linux checkout must be able to execute the documented entry points.
executable_required = [
    "scripts/setup-wsl.sh", "scripts/build.sh", "scripts/run.sh",
    "scripts/verify.sh", "docs/tools/verify_all.sh", "docs/tools/repeat_final.py",
    "scripts/verify-final.sh", "scripts/pressure_qemu.py",
    "docs/tools/compare_upstream.py",
    "docs/tools/qtest_harness_selftest.py", "docs/tools/image_capacity_test.py",
    "docs/tools/verify_mock_evidence.py",
    "scripts/inode_index_ab.sh", "scripts/inode_alloc_scan_ab.sh",
    "scripts/cache_alloc_scan_ab.sh", "scripts/cache_alloc_scan_repeat.sh",
    "scripts/inode_write_ab.sh", "scripts/inode_write_repeat.sh",
    "scripts/inode_clear_ab.sh", "scripts/inode_clear_repeat.sh",
    "scripts/inode_map_ab.sh", "scripts/inode_map_repeat.sh",
    "scripts/cache_pool_ab.sh", "scripts/cache_pool_repeat.sh",
    "scripts/cache_pool_ubsan.sh", "scripts/cache_pool_analyze.py",
    "scripts/inode_directory_ab.sh", "scripts/inode_directory_repeat.sh",
    "scripts/inode_directory_ubsan.sh", "scripts/inode_directory_analyze.py",
    "scripts/file_table_ab.sh", "scripts/file_table_repeat.sh",
    "scripts/file_table_ubsan.sh", "scripts/file_table_analyze.py",
    "scripts/file_io_repeat.sh",
    "scripts/spinlock_build.sh", "scripts/spinlock_repeat.sh",
    "scripts/spinlock_ab.sh", "scripts/spinlock_analyze.py",
    "musl/configure", "boot/generate-image.py",
]
mode_output = subprocess.check_output(
    ["git", "ls-files", "-s", "--", *executable_required], cwd=ROOT)
modes = {}
for line in mode_output.decode("utf-8", "surrogateescape").splitlines():
    metadata, name = line.split("\t", 1)
    modes[name] = metadata.split()[0]
for name in executable_required:
    if modes.get(name) != "100755":
        errors.append(f"missing executable mode: {name}")

# Check relative Markdown links in first-party documentation.
missing_links = []
for doc in [ROOT / "README.md", ROOT / "docs/DESIGN.md", ROOT / "docs/HANDOVER.md",
            ROOT / "docs/COMPETITION-AUDIT.md", ROOT / "docs/tools/README.md",
            ROOT / "docs/optimization-03-allocation-hint.md",
            ROOT / "docs/optimization-04-directory-scan.md",
            ROOT / "docs/optimization-05-inode-allocation.md",
            ROOT / "docs/optimization-06-cache-handoff.md",
            ROOT / "docs/optimization-07-inode-index.md",
            ROOT / "docs/optimization-08-inode-alloc-scan.md",
            ROOT / "docs/optimization-09-bitmap-word-scan.md",
            ROOT / "docs/optimization-10-inode-write-sync.md",
            ROOT / "docs/optimization-11-file-io-chunking.md",
            ROOT / "docs/optimization-12-inode-clear-batch.md",
            ROOT / "docs/optimization-13-inode-map-retention.md",
            ROOT / "docs/optimization-14-cache-object-pool.md",
            ROOT / "docs/optimization-15-directory-map-retention.md",
            ROOT / "docs/optimization-16-file-table-freelist.md",
            ROOT / "docs/optimization-17-directory-name-compare.md",
            ROOT / "docs/optimization-18-spinlock-atomic-acquire.md",
            ROOT / "docs/reliability-final-races.md"]:
    if not doc.exists():
        continue
    for target in re.findall(r"!?\[[^\]]*\]\(([^)]+)\)", doc.read_text(encoding="utf-8")):
        target = target.split("#", 1)[0]
        if not target or "://" in target or target.startswith("mailto:"):
            continue
        if not (doc.parent / target).exists():
            missing_links.append(f"{doc.relative_to(ROOT)} -> {target}")
if missing_links:
    errors.extend(f"broken local link: {item}" for item in missing_links)

# Scan first-party tracked and untracked text. Do not inspect .git/config or
# print the matching value; remote credentials must never enter a report.
files = subprocess.check_output(
    ["git", "ls-files", "-co", "--exclude-standard", "-z"], cwd=ROOT).split(b"\0")
patterns = [
    re.compile(rb"-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----"),
    re.compile(rb"https?://[^\s/:]+:[^\s/@]+@"),
    re.compile(rb"\b(?:ghp|github_pat)_[A-Za-z0-9_]{20,}"),
    re.compile(rb"\bAKIA[0-9A-Z]{16}\b"),
    re.compile(rb"(?i)(?:api[_-]?key|access[_-]?token|password)\s*[:=]\s*['\"][^'\"]{8,}['\"]"),
]
suspects = []
scanned = 0
for raw in files:
    if not raw:
        continue
    rel = Path(raw.decode("utf-8", "surrogateescape"))
    if rel.parts[0] in {"musl", "build", ".git"} or rel.suffix in {".pdf", ".png", ".img", ".bin", ".elf"}:
        continue
    path = ROOT / rel
    if not path.is_file():
        continue
    data = path.read_bytes()
    if b"\0" in data:
        continue
    scanned += 1
    for number, line in enumerate(data.splitlines(), 1):
        for pattern in patterns:
            if pattern.search(line):
                suspects.append(f"{rel.as_posix()}:{number}")
                break
if suspects:
    errors.extend(f"credential-like content: {item}" for item in suspects)

# Verify saved evidence, not merely the last command's exit code.
markers = {
    "docs/logs/cache-alloc-test.log": ["cache_alloc_test: OK"],
    "docs/logs/cache-handoff-test.log": ["cache_handoff_test: OK"],
    "docs/logs/cache-pool-test.log": [
        "sequential_reuse: empty=1 one_block=1 ten_block=9 steady=0",
        "concurrent_reuse: workers=8 rounds=100 allocs=0 frees=0",
        "pool_bounds: wave1_allocs=200 frees=40 live=164",
        "pool_bounds: wave2_allocs=40 frees=40 live=164",
        "allocation_failure: recovered=OK", "cache_pool_test: OK"],
    "docs/logs/cache-pool-repeat.log": ["run=20 sequential_reuse:", "runs=20 failures=0"],
    "docs/logs/cache-pool-ubsan.log": [
        "cache_pool_test: OK", "cache_crash_test: OK",
        '(info) "dir" passed.', "txn_1block:", "UBSAN_EXIT=0"],
    "docs/logs/cache-pool-official-cache-test.log": [
        "(info) OK: 23 tests passed."],
    "docs/logs/cache-pool-ab-sanitized.log": [
        "round=1 variant=baseline", "round=5 variant=optimized",
        "txn_1block:", "txn_10blocks:", "hot_lookup:"],
    "docs/logs/cache-pool-ab-sanitized-summary.log": [
        "txn_1block: baseline_median=1.422 optimized_median=1.479",
        "txn_10blocks: baseline_median=7.557 optimized_median=7.664",
        "hot_lookup: baseline_median=0.125 optimized_median=0.128"],
    "docs/logs/cache-pool-ab.log": [
        "round=1 variant=baseline", "round=9 variant=optimized",
        "txn_1block:", "txn_10blocks:", "hot_lookup:"],
    "docs/logs/cache-pool-ab-summary.log": [
        "txn_1block: baseline_median=1.589 optimized_median=1.593",
        "txn_10blocks: baseline_median=8.520 optimized_median=8.326",
        "hot_lookup: baseline_median=0.141 optimized_median=0.140"],
    "docs/logs/cache-pool-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-directory-test.log": [
        "directory_direct_12: tail_acquires=12 indirect=0 miss_acquires=12",
        "directory_indirect_140: boundary_acquires=14 tail_acquires=141 indirect=1",
        "directory_indirect_140_miss: acquires=141 indirect=1",
        "directory_sparse_140: later_acquires=70 indirect=1 duplicate=rejected insert=reused",
        "inode_directory_test: OK"],
    "docs/logs/inode-directory-repeat.log": [
        "run=20 directory_direct_12:", "runs=20 failures=0"],
    "docs/logs/inode-directory-ubsan.log": [
        "UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all",
        "inode_directory_test: OK", "inode_lookup_test: OK",
        "inode_map_test: OK", "(info) OK: 23 tests passed.",
        "cache_crash_test: OK", "lookup_indirect140_tail:",
        "UBSAN_EXIT=0"],
    "docs/logs/inode-directory-ab.log": [
        "round=1 variant=baseline", "round=9 variant=optimized",
        "lookup_direct12_tail:", "lookup_indirect32_tail:",
        "lookup_indirect140_tail:", "lookup_indirect140_miss:"],
    "docs/logs/inode-directory-ab-summary.log": [
        "lookup_direct12_first: baseline_median=0.151 optimized_median=0.153",
        "lookup_direct12_tail: baseline_median=2.863 optimized_median=2.838",
        "lookup_direct12_miss: baseline_median=2.847 optimized_median=2.819",
        "lookup_indirect32_tail: baseline_median=20.962 optimized_median=18.089",
        "lookup_indirect32_miss: baseline_median=20.543 optimized_median=17.887",
        "lookup_indirect140_tail: baseline_median=96.296 optimized_median=75.759",
        "lookup_indirect140_miss: baseline_median=95.141 optimized_median=75.964",
        "lookup_indirect140_tail ownership baseline=[(804000, 804000, 384000)] optimized=[(423000, 423000, 3000)]",
        "lookup_indirect140_miss reads: [420000, 423000]"],
    "docs/logs/inode-directory-results.log": [
        "lookup_direct12_tail:", "lookup_indirect32_tail:",
        "lookup_indirect140_tail:", "lookup_indirect140_miss:"],
    "docs/logs/inode-directory-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/file-table-baseline-test.log": [
        "file_table_test: retired slots were not reused as a LIFO stack",
        "BASELINE_EXIT=1"],
    "docs/logs/file-table-test.log": [
        "file_table_exhaustion: capacity=65536 recycled=LIFO dup=delayed",
        "file_table_drain: unique=65536 exhaustion=OK",
        "file_table_concurrent: workers=8 rounds=5000 allocations=40000 duplicates=0 post_stress=65536",
        "file_table_test: OK"],
    "docs/logs/file-table-repeat.log": [
        "run=20 file_table_exhaustion:", "runs=20 failures=0"],
    "docs/logs/file-table-ubsan.log": [
        "UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all",
        "file_table_test: OK", "file_io_test: OK",
        "(info) OK: 23 tests passed.", "cache_crash_test: OK",
        "cache_handoff_test: OK", "file_alloc_tail_65535:", "UBSAN_EXIT=0"],
    "docs/logs/file-table-ab.log": [
        "round=1 variant=baseline", "round=9 variant=optimized",
        "file_alloc_steady:", "file_alloc_tail_32768:",
        "file_alloc_tail_65535:"],
    "docs/logs/file-table-ab-summary.log": [
        "file_alloc_steady: baseline_median=0.088 optimized_median=0.085",
        "file_alloc_tail_32768: baseline_median=32.270 optimized_median=0.085",
        "file_alloc_tail_65535: baseline_median=64.639 optimized_median=0.084"],
    "docs/logs/file-table-results.log": [
        "file_alloc_steady:", "file_alloc_tail_32768:",
        "file_alloc_tail_65535:"],
    "docs/logs/file-table-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-directory-name-ab.log": [
        "round=1 variant=baseline", "round=9 variant=optimized",
        "lookup_direct12_tail:", "lookup_direct12_miss:",
        "lookup_indirect32_tail:", "lookup_indirect140_tail:",
        "lookup_indirect140_miss:"],
    "docs/logs/inode-directory-name-ab-summary.log": [
        "lookup_direct12_tail: baseline_median=2.041 optimized_median=1.634",
        "lookup_direct12_miss: baseline_median=1.963 optimized_median=1.299",
        "lookup_indirect32_tail: baseline_median=14.763 optimized_median=13.726",
        "lookup_indirect32_miss: baseline_median=14.495 optimized_median=12.893",
        "lookup_indirect140_tail: baseline_median=62.470 optimized_median=56.432",
        "lookup_indirect140_miss: baseline_median=61.818 optimized_median=54.878",
        "lookup_indirect140_tail ownership baseline=[(423000, 423000, 3000)] optimized=[(423000, 423000, 3000)]",
        "lookup_indirect140_miss reads: [423000]"],
    "docs/logs/inode-directory-name-repeat.log": [
        "run=20 inode_lookup_names:", "runs=20 failures=0"],
    "docs/logs/inode-directory-name-ubsan.log": [
        "UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all",
        "inode_lookup_names: full14 empty NUL-tail common-prefix OK",
        "inode_lookup_test: OK", "inode_directory_test: OK",
        "inode_map_test: OK", "(info) OK: 23 tests passed.",
        "cache_crash_test: OK", "lookup_indirect140_tail:",
        "UBSAN_EXIT=0", "EXTENDED_UBSAN_EXIT=0"],
    "docs/logs/inode-directory-name-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-directory-name-length-ab.log": [
        "round=1 variant=baseline", "round=9 variant=optimized",
        "lookup_direct12_first:", "lookup_direct12_tail:",
        "lookup_direct12_miss:", "lookup_indirect140_miss:"],
    "docs/logs/inode-directory-name-length-ab-summary.log": [
        "lookup_direct12_tail: baseline_median=2.583 optimized_median=2.480",
        "lookup_direct12_miss: baseline_median=2.055 optimized_median=2.112",
        "lookup_indirect32_tail: baseline_median=15.402 optimized_median=15.330",
        "lookup_indirect140_miss: baseline_median=59.650 optimized_median=59.876",
        "lookup_indirect140_tail ownership baseline=[(423000, 423000, 3000)] optimized=[(423000, 423000, 3000)]"],
    "docs/logs/inode-directory-name-length-baseline-repeat.log": [
        "baseline_runs=20 failures=0"],
    "docs/logs/inode-directory-name-length-candidate-repeat.log": [
        "candidate_runs=20 failures=0"],
    "docs/logs/inode-directory-name-length-test.log": [
        "inode_lookup_names: full14 empty NUL-tail common-prefix OK",
        "inode_lookup_test: OK"],
    "docs/logs/inode-directory-name-length-full-gate.log": [
        "lab1-gate-run1.log: PASS", "Usage: 1186",
        "lab2-gate-run1.log: PASS", "lab3-gate-run1.log: PASS",
        "USERTESTS: OK", "MMAPTEST: OK", "SHELL_IO: OK",
        "CONSOLE_EOF: OK", "FULL_GATE_EXIT=0"],
    "docs/logs/slab-selector-final-gate.log": [
        "slab_selector_cycles workload=alloc_free_kalloc_test_mix",
        "slab_select_test: equivalent sizes=1..2048 PASS",
        "slab_select_test: PASS"],
    "docs/logs/slab-selector-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK", "FULL_GATE_EXIT=0"],
    "docs/logs/slab-selector-ab-summary.log": [
        "short: loop_median=", "mixed: loop_median=",
        "alloc_free_kalloc_test_mix:"],
    "docs/logs/spinlock-test.log": [
        "spinlock_basic: acquire fail preserve release OK",
        "spinlock_concurrent: workers=8 rounds=2500 updates=20000 OK",
        "spinlock_handoff: transfers=10000 produced=10000 consumed=10000 OK",
        "spinlock_test: OK"],
    "docs/logs/spinlock-baseline-repeat.log": ["run=20 spinlock_basic:",
        "runs=20 failures=0"],
    "docs/logs/spinlock-repeat.log": ["run=20 spinlock_basic:",
        "runs=20 failures=0"],
    "docs/logs/spinlock-ab.log": [
        "round=1 variant=baseline", "round=9 variant=optimized",
        "spinlock_steady:", "spinlock_held:", "spinlock_contended:"],
    "docs/logs/spinlock-ab-summary.log": [
        "spinlock_steady: baseline_median=2.282 optimized_median=2.281",
        "spinlock_held: baseline_median=1.142 optimized_median=1.768",
        "spinlock_contended: baseline_median=8.030 optimized_median=6.214"],
    "docs/logs/spinlock-asm.log": [
        "baseline x86-64 try_acquire_spinlock", "movzbl", "xchg",
        "optimized x86-64 try_acquire_spinlock", "__aarch64_swp1_acq"],
    "docs/logs/spinlock-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/cache-handoff-repeat.log": ["runs=20 failures=0"],
    "docs/logs/cache-lock-ubsan.log": [
        "(info) OK: 23 tests passed.", "cache_crash_test: OK",
        "cache_handoff_test: OK", "UBSAN_EXIT=0"],
    "docs/logs/cache-lock-ab.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===",
        "txn_1block:", "txn_10blocks:", "hot_lookup:"],
    "docs/logs/inode-index-test.log": ["inode_index_test: OK"],
    "docs/logs/inode-index-repeat.log": ["run=20 PASS", "runs=20 failures=0"],
    "docs/logs/inode-index-ubsan.log": [
        "inode_index_test: OK", "inode_index_bench_EXIT=0", "UBSAN_EXIT=0"],
    "docs/logs/inode-index-ab.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===",
        "inode_index_mru:", "inode_index_lru:", "inode_index_mixed:"],
    "docs/logs/inode-index-full-gate-final.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-alloc-scan-repeat.log": [
        "run=20 PASS", "runs=20 failures=0"],
    "docs/logs/inode-alloc-scan-ubsan.log": [
        "inode_alloc_test: OK", "inode_test_EXIT=0", "cache_test_EXIT=0",
        "inode_alloc_bench_EXIT=0", "UBSAN_EXIT=0"],
    "docs/logs/inode-alloc-scan-ab.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===",
        "inode_alloc_sequential:", "inode_alloc_tail_reuse:",
        "inode_alloc_full_scan:"],
    "docs/logs/inode-alloc-scan-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/cache-alloc-scan-ab-initial.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===",
        "alloc_sequential:", "alloc_tail_reuse:", "alloc_full_scan:"],
    "docs/logs/cache-alloc-scan-ab.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===",
        "alloc_sequential:", "alloc_tail_reuse:", "alloc_full_scan:"],
    "docs/logs/cache-alloc-scan-repeat.log": [
        "run=20 cache_alloc_test: OK", "runs=20 failures=0"],
    "docs/logs/cache-alloc-scan-ubsan.log": [
        "cache_alloc_test: OK", "(info) OK: 23 tests passed.",
        "cache_crash_test: OK", "cache_alloc_scan_bench_EXIT=0",
        "UBSAN_EXIT=0"],
    "docs/logs/cache-alloc-scan-results.log": [
        "alloc_sequential:", "alloc_tail_reuse:", "alloc_full_scan:"],
    "docs/logs/cache-alloc-scan-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/file-io-baseline-failure.log": [
        "baseline=7a8fc2f:src/fs/file.c", "file_io_test: write must reuse one PAGE_SIZE / 2 kernel buffer",
        "BASELINE_EXIT=1", "optimized_file_restored=yes", "file_io_test: OK"],
    "docs/logs/file-io-test.log": ["file_io_test: OK"],
    "docs/logs/file-io-repeat.log": [
        "run=20 file_io_test: OK", "runs=20 failures=0"],
    "docs/logs/file-io-ubsan.log": [
        "file_io_test: OK", "(info) OK: 23 tests passed.",
        "cache_crash_test: OK", "UBSAN_EXIT=0"],
    "docs/logs/file-io-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK",
        "MMAPTEST: OK", "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-write-test.log": ["inode_write_test: OK"],
    "docs/logs/inode-write-repeat.log": [
        "run=20 inode_write_test: OK", "runs=20 failures=0"],
    "docs/logs/inode-write-ubsan.log": [
        "inode_write_test: OK", "write_new_4k:", "write_append_3k5:",
        "write_overwrite_4k:", "(info) OK: 23 tests passed.",
        "cache_crash_test: OK", "UBSAN_EXIT=0"],
    "docs/logs/inode-write-ab.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===",
        "write_new_4k:", "write_append_3k5:", "write_overwrite_4k:"],
    "docs/logs/inode-write-results.log": [
        "write_new_4k:", "write_append_3k5:", "write_overwrite_4k:"],
    "docs/logs/inode-write-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-clear-baseline-test.log": [
        "free_calls=141", "immediate_clear:", "inode_clear_test: OK"],
    "docs/logs/inode-clear-baseline-bench.log": [
        "clear_direct_12:", "clear_max_140:"],
    "docs/logs/inode-clear-test.log": [
        "max_file_clear:", "free_many_calls=1", "cross_bitmap_clear:",
        "inode_clear_test: OK"],
    "docs/logs/inode-clear-repeat.log": [
        "run=20 max_file_clear:", "runs=20 failures=0"],
    "docs/logs/inode-clear-ubsan.log": [
        "UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all",
        "inode_clear_test: OK", "(info) OK: 23 tests passed.",
        "inode_test: 8 required cases passed", "cache_crash_test: 22/22 recovered",
        "clear_max_140:", "UBSAN_EXIT=0"],
    "docs/logs/inode-clear-ab.log": [
        "round=1 variant=baseline", "round=5 variant=optimized",
        "clear_single_1:", "clear_direct_12:", "clear_max_140:"],
    "docs/logs/inode-clear-results.log": [
        "clear_single_1:", "clear_direct_12:", "clear_max_140:"],
    "docs/logs/inode-clear-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-map-test.log": ["inode_map_test: OK"],
    "docs/logs/inode-map-repeat.log": [
        "run=20 read_indirect_128:", "runs=20 failures=0"],
    "docs/logs/inode-map-ubsan.log": [
        "UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all",
        "inode_map_test: OK", "read_indirect_128:", "write_indirect_8:",
        "(info) OK: 23 tests passed.", '(info) "dir" passed.',
        "cache_crash_test: OK", "UBSAN_EXIT=0"],
    "docs/logs/inode-map-ab.log": [
        "round=1 variant=baseline", "round=5 variant=optimized",
        "read_direct_12:", "read_indirect_1:", "read_indirect_128:",
        "read_max_140:", "write_indirect_8:"],
    "docs/logs/inode-map-baseline-bench.log": [
        "read_indirect_128:", "read_max_140:", "write_indirect_8:"],
    "docs/logs/inode-map-optimized-bench.log": [
        "read_indirect_128:", "read_max_140:", "write_indirect_8:"],
    "docs/logs/inode-map-results.log": [
        "read_direct_12:", "read_indirect_1:", "read_indirect_128:",
        "read_max_140:", "write_indirect_8:"],
    "docs/logs/inode-map-full-gate.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-lookup-test.log": [
        "inode_lookup_names: full14 empty NUL-tail common-prefix OK",
        "inode_lookup_test: OK"],
    "docs/logs/inode-alloc-test.log": ["inode_alloc_test: OK"],
    "docs/logs/inode-alloc-repeat.log": ["run=20 PASS", "runs=20 failures=0"],
    "docs/logs/inode-alloc-ubsan.log": ["inode_alloc_test: OK", "UBSAN_EXIT=0"],
    "docs/logs/inode-alloc-ab.log": [
        "=== round 1 baseline ===", "=== round 5 optimized ===", "inode_alloc_sequential:",
        "inode_alloc_tail_reuse:", "inode_alloc_full_scan:"],
    "docs/logs/inode-full-gate-final.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/cache-full-gate-final.log": [
        "lab1-gate-run1.log: PASS", "lab1-gate-run2.log: PASS",
        "lab1-gate-run3.log: PASS", "lab2-gate-run1.log: PASS",
        "lab3-gate-run1.log: PASS", "USERTESTS: OK", "MMAPTEST: OK",
        "SHELL_IO: OK", "CONSOLE_EOF: OK"],
    "docs/logs/inode-lookup-ubsan.log": [
        "inode_lookup_test: OK", "UBSan result: PASS"],
    "docs/logs/optimization-inode-ab.log": [
        "round-1-baseline", "round-5-optimized", "lookup_first:",
        "lookup_tail:", "lookup_miss:"],
    "docs/logs/optimization-inode-results.log": [
        "lookup_first:", "lookup_tail:", "lookup_miss:"],
    "docs/logs/cache-crash-injection.log": ["cache_crash_test: OK"],
    "docs/logs/final-qtests-output.log": [
        "USERTESTS: OK", "MMAPTEST: OK", "SHELL_IO: OK", "CONSOLE_EOF: OK",
        "FILESYSTEM_SMOKE: OK", "DEVICE_FILE: OK"],
    "docs/logs/final-regression-summary.log": [
        "USERTESTS: OK", "MMAPTEST: OK", "SHELL_IO: OK", "CONSOLE_EOF: OK",
        "FILESYSTEM_SMOKE: OK", "DEVICE_FILE: OK"],
    "docs/logs/final-regression-native.log": [
        "$ mkdir qt-dir-", "$ echo hello > qt-", "$ cat qt-", "hello",
        "$ ls", "qt-dir-", "qt-", "$ echo device-write > console",
        "device-write", "$ cat < console", "console-read-payload",
        "dup3 test ok", "usertests: all tests succeeded"],
    "docs/logs/final-repeat-summary.log": ["runs=30", "failures=[]"],
    "docs/logs/final-virtio-race-evidence.log": [
        "disk.virtq.last_used_idx = 30637", "disk.virtq.used->idx = 30638",
        "VIRTIO_REG_INTERRUPT_STATUS = 0x0"],
    "docs/logs/final-uart-race-evidence.log": [
        "t$ cat qt-io.txt", "exec tcat failed"],
    "docs/logs/lab5-cache-test.log": [
        "(info) OK: 14 non-pressure tests passed; parallel tests not run."],
    "docs/logs/lab6-inode-test.log": [
        f'(info) "{case}" passed.' for case in
        ("init", "alloc", "sync", "touch", "share", "small_file", "large_file", "dir")
    ],
    "docs/logs/optimization-alloc-ab.log": [
        "alloc_sequential:", "alloc_tail_reuse:", "alloc_full_scan:"],
    "docs/logs/optimization-cache-results.log": [
        "txn_1block:", "txn_10blocks:", "hot_lookup:", "alloc_sequential:",
        "alloc_tail_reuse:", "alloc_full_scan:"],
}
preflight = os.environ.get("OS_LAB_AUDIT_PREFLIGHT") == "1"
stale_final_logs = {
    "docs/logs/final-qtests-output.log",
    "docs/logs/final-regression-summary.log",
    "docs/logs/final-regression-native.log",
}
for name, required in markers.items():
    path = ROOT / name
    if not path.is_file():
        continue  # Already reported as missing only when in REQUIRED.
    if preflight and name in stale_final_logs:
        continue
    text = path.read_text(encoding="utf-8", errors="replace")
    text = re.sub(r"\x1b\[[0-9;?]*[ -/]*[@-~]", "", text)
    if name == "docs/logs/lab6-inode-test.log" and ("(error)" in text or "(fatal)" in text):
        errors.append("inode_test emitted error/fatal output")
    for marker in required:
        if marker not in text:
            errors.append(f"evidence marker absent: {name}: {marker}")

guest_log = (ROOT / "docs/logs/final-regression-native.log").read_text(
    encoding="utf-8", errors="replace")
if not preflight and guest_log.count("console-read-payload") < 2:
    errors.append("console device-file log lacks UART echo and returned payload")

# The latest optimization has multi-run evidence; verify its structure rather
# than accepting only a final summary line.
map_repeat = (ROOT / "docs/logs/inode-map-repeat.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^run=\d+ ", map_repeat, re.MULTILINE)) != 20:
    errors.append("inode mapping repeat log does not contain exactly 20 runs")
if map_repeat.count("inode_map_test: OK") != 20:
    errors.append("inode mapping repeat log does not contain 20 successful tests")
map_ab = (ROOT / "docs/logs/inode-map-ab.log").read_text(
    encoding="utf-8", errors="replace")
for variant in ("baseline", "optimized"):
    if map_ab.count(f"variant={variant}") != 5:
        errors.append(f"inode mapping A/B log lacks five {variant} runs")
map_results = (ROOT / "docs/logs/inode-map-results.log").read_text(
    encoding="utf-8", errors="replace")
for name in ("read_direct_12:", "read_indirect_1:", "read_indirect_128:",
             "read_max_140:", "write_indirect_8:"):
    if map_results.count(name) != 3:
        errors.append(f"inode mapping gate benchmark lacks three {name} runs")
map_ubsan = (ROOT / "docs/logs/inode-map-ubsan.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^checkpoint write \d+/22: recovered$", map_ubsan,
                  re.MULTILINE)) != 22:
    errors.append("inode mapping UBSan log lacks 22 recovered crash points")

pool_repeat = (ROOT / "docs/logs/cache-pool-repeat.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^run=\d+ ", pool_repeat, re.MULTILINE)) != 20:
    errors.append("cache pool repeat log does not contain exactly 20 runs")
if pool_repeat.count("cache_pool_test: OK") != 20:
    errors.append("cache pool repeat log does not contain 20 successful tests")
for name, rounds in (("cache-pool-ab-sanitized.log", 5),
                     ("cache-pool-ab.log", 9)):
    text = (ROOT / "docs/logs" / name).read_text(
        encoding="utf-8", errors="replace")
    for variant in ("baseline", "optimized"):
        if text.count(f"variant={variant}") != rounds:
            errors.append(f"{name} lacks {rounds} {variant} runs")
pool_ubsan = (ROOT / "docs/logs/cache-pool-ubsan.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^checkpoint write \d+/22: recovered$", pool_ubsan,
                  re.MULTILINE)) != 22:
    errors.append("cache pool UBSan log lacks 22 recovered crash points")

directory_repeat = (ROOT / "docs/logs/inode-directory-repeat.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^run=\d+ ", directory_repeat, re.MULTILINE)) != 20:
    errors.append("directory mapping repeat log does not contain exactly 20 runs")
if directory_repeat.count("inode_directory_test: OK") != 20:
    errors.append("directory mapping repeat log does not contain 20 successful tests")
directory_ab = (ROOT / "docs/logs/inode-directory-ab.log").read_text(
    encoding="utf-8", errors="replace")
for variant in ("baseline", "optimized"):
    if directory_ab.count(f"variant={variant}") != 9:
        errors.append(f"directory mapping A/B log lacks nine {variant} runs")
directory_results = (ROOT / "docs/logs/inode-directory-results.log").read_text(
    encoding="utf-8", errors="replace")
for name in ("lookup_direct12_first:", "lookup_direct12_tail:",
             "lookup_direct12_miss:", "lookup_indirect32_first:",
             "lookup_indirect32_tail:", "lookup_indirect32_miss:",
             "lookup_indirect140_first:", "lookup_indirect140_tail:",
             "lookup_indirect140_miss:"):
    if directory_results.count(name) != 3:
        errors.append(f"directory mapping gate benchmark lacks three {name} runs")
directory_ubsan = (ROOT / "docs/logs/inode-directory-ubsan.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^checkpoint write \d+/22: recovered$", directory_ubsan,
                  re.MULTILINE)) != 22:
    errors.append("directory mapping UBSan log lacks 22 recovered crash points")

file_table_repeat = (ROOT / "docs/logs/file-table-repeat.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^run=\d+ ", file_table_repeat, re.MULTILINE)) != 20:
    errors.append("file table repeat log does not contain exactly 20 runs")
if file_table_repeat.count("file_table_test: OK") != 20:
    errors.append("file table repeat log does not contain 20 successful tests")
file_table_ab = (ROOT / "docs/logs/file-table-ab.log").read_text(
    encoding="utf-8", errors="replace")
for variant in ("baseline", "optimized"):
    if file_table_ab.count(f"variant={variant}") != 9:
        errors.append(f"file table A/B log lacks nine {variant} runs")
file_table_results = (ROOT / "docs/logs/file-table-results.log").read_text(
    encoding="utf-8", errors="replace")
for name in ("file_alloc_steady:", "file_alloc_tail_32768:",
             "file_alloc_tail_65535:"):
    if file_table_results.count(name) != 3:
        errors.append(f"file table gate benchmark lacks three {name} runs")
file_table_ubsan = (ROOT / "docs/logs/file-table-ubsan.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^checkpoint write \d+/22: recovered$", file_table_ubsan,
                  re.MULTILINE)) != 22:
    errors.append("file table UBSan log lacks 22 recovered crash points")

name_repeat = (ROOT / "docs/logs/inode-directory-name-repeat.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^run=\d+ ", name_repeat, re.MULTILINE)) != 20:
    errors.append("directory name repeat log does not contain exactly 20 runs")
if name_repeat.count("inode_lookup_test: OK") != 20:
    errors.append("directory name repeat log does not contain 20 successful tests")
name_ab = (ROOT / "docs/logs/inode-directory-name-ab.log").read_text(
    encoding="utf-8", errors="replace")
for variant in ("baseline", "optimized"):
    if name_ab.count(f"variant={variant}") != 9:
        errors.append(f"directory name A/B log lacks nine {variant} runs")
name_ubsan = (ROOT / "docs/logs/inode-directory-name-ubsan.log").read_text(
    encoding="utf-8", errors="replace")
if len(re.findall(r"^checkpoint write \d+/22: recovered$", name_ubsan,
                  re.MULTILINE)) != 22:
    errors.append("directory name UBSan log lacks 22 recovered crash points")

for log_name in ("spinlock-repeat.log", "spinlock-baseline-repeat.log"):
    repeat = (ROOT / "docs/logs" / log_name).read_text(
        encoding="utf-8", errors="replace")
    if len(re.findall(r"^run=\d+ ", repeat, re.MULTILINE)) != 20:
        errors.append(f"{log_name} does not contain exactly 20 runs")
    if repeat.count("spinlock_test: OK") != 20:
        errors.append(f"{log_name} does not contain 20 successful tests")
spinlock_ab = (ROOT / "docs/logs/spinlock-ab.log").read_text(
    encoding="utf-8", errors="replace")
for variant in ("baseline", "optimized"):
    if spinlock_ab.count(f"variant={variant}") != 9:
        errors.append(f"spinlock A/B log lacks nine {variant} runs")
for name in ("spinlock_steady:", "spinlock_held:", "spinlock_contended:"):
    if spinlock_ab.count(name) != 18:
        errors.append(f"spinlock A/B log lacks 18 {name} measurements")

print(f"Required files checked: {len(REQUIRED)}")
print(f"First-party text files scanned for credentials: {scanned}")
print(f"Executable entry points checked: {len(executable_required)}")
print(f"Local documentation links checked: {len(missing_links)} broken")
if errors:
    for error in errors:
        print(f"FAIL: {error}")
    sys.exit(1)
print("PASS: delivery audit")
