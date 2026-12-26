#!/usr/bin/env bash
set -euo pipefail

ROOT="${1:-/root/OS_LAB}"
cd "$ROOT"

# Lab gates boot the disk image before the final clean build. Prepare the
# vendored libc specs and a current image so the gate also works from a clean
# checkout rather than depending on a previous build directory.
cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0
cmake --build build --target libc -j4 > docs/logs/libc-build.log 2>&1
cmake --build build --target image -j4 > docs/logs/gate-image-build.log 2>&1

python3 docs/tools/lab_gates.py --gate 1 --runs 3
python3 docs/tools/lab_gates.py --gate 2 --runs 1
python3 docs/tools/lab_gates.py --gate 3 --runs 1

rm -rf src/fs/test/build
cmake -S src/fs/test -B src/fs/test/build \
    -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build src/fs/test/build --target cache_test file_table_test file_table_bench
cmake -E chdir src/fs/test/build stdbuf -oL ./cache_test --no-pressure \
    > docs/logs/lab5-cache-test.log 2>&1
cmake --build src/fs/test/build --target inode_test
cmake -E chdir src/fs/test/build stdbuf -oL ./inode_test > docs/logs/lab6-inode-test.log 2>&1
cmake --build src/fs/test/build --target file_io_test
./src/fs/test/build/file_io_test > docs/logs/file-io-test.log
./src/fs/test/build/file_table_test > docs/logs/file-table-test.log
cmake --build src/fs/test/build --target cache_crash_test cache_bench cache_alloc_test cache_alloc_bench cache_alloc_scan_bench cache_handoff_test cache_pool_test inode_lookup_test inode_lookup_bench inode_directory_test inode_directory_bench inode_alloc_test inode_alloc_bench inode_index_test inode_index_bench inode_write_test inode_write_bench inode_clear_test inode_clear_bench inode_map_test inode_map_bench file_table_test file_table_bench
./src/fs/test/build/cache_crash_test > docs/logs/cache-crash-injection.log
./src/fs/test/build/cache_alloc_test > docs/logs/cache-alloc-test.log
./src/fs/test/build/cache_handoff_test > docs/logs/cache-handoff-test.log
./src/fs/test/build/cache_pool_test > docs/logs/cache-pool-test.log
./src/fs/test/build/inode_lookup_test > docs/logs/inode-lookup-test.log
./src/fs/test/build/inode_directory_test > docs/logs/inode-directory-test.log
./src/fs/test/build/inode_alloc_test > docs/logs/inode-alloc-test.log
./src/fs/test/build/inode_index_test > docs/logs/inode-index-test.log
./src/fs/test/build/inode_write_test > docs/logs/inode-write-test.log
./src/fs/test/build/inode_clear_test > docs/logs/inode-clear-test.log
./src/fs/test/build/inode_map_test > docs/logs/inode-map-test.log
for run in 1 2 3; do
    ./src/fs/test/build/cache_bench
    ./src/fs/test/build/cache_alloc_bench
done > docs/logs/optimization-cache-results.log
for run in 1 2 3; do
    ./src/fs/test/build/inode_lookup_bench
    ./src/fs/test/build/inode_alloc_bench
    ./src/fs/test/build/inode_index_bench
done > docs/logs/optimization-inode-results.log
for run in 1 2 3; do
    ./src/fs/test/build/cache_alloc_scan_bench
done > docs/logs/cache-alloc-scan-results.log
for run in 1 2 3; do
    ./src/fs/test/build/inode_write_bench
done > docs/logs/inode-write-results.log
for run in 1 2 3; do
    ./src/fs/test/build/inode_clear_bench
done > docs/logs/inode-clear-results.log
for run in 1 2 3; do
    ./src/fs/test/build/inode_map_bench
done > docs/logs/inode-map-results.log
for run in 1 2 3; do
    ./src/fs/test/build/inode_directory_bench
done > docs/logs/inode-directory-results.log
for run in 1 2 3; do
    ./src/fs/test/build/file_table_bench
done > docs/logs/file-table-results.log

# The filesystem Mock lock hides try_acquire_spinlock; compile the real C file
# through the native architecture shim so the full gate covers this hot path.
scripts/spinlock_build.sh "$PWD" build/spinlock-native
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    ./build/spinlock-native/spinlock_test --check > docs/logs/spinlock-test.log

python3 - <<'PY'
from pathlib import Path
cache = Path("docs/logs/lab5-cache-test.log").read_text()
inode = Path("docs/logs/lab6-inode-test.log").read_text()
crash = Path("docs/logs/cache-crash-injection.log").read_text()
alloc = Path("docs/logs/cache-alloc-test.log").read_text()
handoff = Path("docs/logs/cache-handoff-test.log").read_text()
pool = Path("docs/logs/cache-pool-test.log").read_text()
lookup = Path("docs/logs/inode-lookup-test.log").read_text()
inode_directory = Path("docs/logs/inode-directory-test.log").read_text()
inode_alloc = Path("docs/logs/inode-alloc-test.log").read_text()
inode_index = Path("docs/logs/inode-index-test.log").read_text()
inode_write = Path("docs/logs/inode-write-test.log").read_text()
inode_clear = Path("docs/logs/inode-clear-test.log").read_text()
inode_map = Path("docs/logs/inode-map-test.log").read_text()
file_io = Path("docs/logs/file-io-test.log").read_text()
file_table = Path("docs/logs/file-table-test.log").read_text()
spinlock = Path("docs/logs/spinlock-test.log").read_text()
file_table_results = Path("docs/logs/file-table-results.log").read_text()
inode_write_results = Path("docs/logs/inode-write-results.log").read_text()
inode_clear_results = Path("docs/logs/inode-clear-results.log").read_text()
inode_map_results = Path("docs/logs/inode-map-results.log").read_text()
inode_directory_results = Path("docs/logs/inode-directory-results.log").read_text()
if "file_io_test: OK" not in file_io:
    raise SystemExit("regular-file large I/O test did not pass")
for marker in ("file_table_exhaustion: capacity=65536 recycled=LIFO dup=delayed",
               "file_table_drain: unique=65536 exhaustion=OK",
               "file_table_concurrent: workers=8 rounds=5000 allocations=40000 duplicates=0 post_stress=65536",
               "file_table_test: OK"):
    if marker not in file_table:
        raise SystemExit(f"file table test missing {marker}")
for name in ("file_alloc_steady:", "file_alloc_tail_32768:",
             "file_alloc_tail_65535:"):
    if file_table_results.count(name) != 3:
        raise SystemExit(f"file table gate benchmark lacks three {name} runs")
if "cache_crash_test: OK" not in crash:
    raise SystemExit("checkpoint crash injection did not pass")
if "cache_alloc_test: OK" not in alloc:
    raise SystemExit("block allocation hint test did not pass")
if "cache_handoff_test: OK" not in handoff:
    raise SystemExit("cache ownership handoff test did not pass")
for marker in ("sequential_reuse: empty=1 one_block=1 ten_block=9 steady=0",
               "concurrent_reuse: workers=8 rounds=100 allocs=0 frees=0",
               "pool_bounds: wave1_allocs=200 frees=40 live=164",
               "pool_bounds: wave2_allocs=40 frees=40 live=164",
               "allocation_failure: recovered=OK", "cache_pool_test: OK"):
    if marker not in pool:
        raise SystemExit(f"cache transaction pool test missing {marker}")
if "inode_lookup_names: full14 empty NUL-tail common-prefix OK" not in lookup:
    raise SystemExit("directory name comparison semantics test did not pass")
if "inode_lookup_test: OK" not in lookup:
    raise SystemExit("directory block scan test did not pass")
for marker in ("directory_direct_12: tail_acquires=12 indirect=0 miss_acquires=12",
               "directory_indirect_140: boundary_acquires=14 tail_acquires=141 indirect=1",
               "directory_indirect_140_miss: acquires=141 indirect=1",
               "directory_sparse_140: later_acquires=70 indirect=1 duplicate=rejected insert=reused",
               "inode_directory_test: OK"):
    if marker not in inode_directory:
        raise SystemExit(f"directory indirect mapping test missing {marker}")
if "inode_alloc_test: OK" not in inode_alloc:
    raise SystemExit("inode allocation hint/concurrency test did not pass")
if "inode_index_test: OK" not in inode_index:
    raise SystemExit("in-memory inode index test did not pass")
if "inode_write_test: OK" not in inode_write:
    raise SystemExit("inode write sync coalescing test did not pass")
if "shared_writeback_budget: boundary=direct-to-indirect distinct=7 limit=10" not in inode_write:
    raise SystemExit("shared mmap writeback transaction budget test did not pass")
if "inode_clear_test: OK" not in inode_clear:
    raise SystemExit("inode clear batch-free test did not pass")
if "inode_map_test: OK" not in inode_map:
    raise SystemExit("inode indirect mapping test did not pass")
for marker in ("spinlock_basic: acquire fail preserve release OK",
               "spinlock_concurrent: workers=8 rounds=2500 updates=20000 OK",
               "spinlock_handoff: transfers=10000 produced=10000 consumed=10000 OK",
               "spinlock_test: OK"):
    if marker not in spinlock:
        raise SystemExit(f"native spinlock test missing {marker}")
for name in ("write_new_4k:", "write_append_3k5:", "write_overwrite_4k:"):
    if name not in inode_write_results:
        raise SystemExit(f"inode write benchmark missing {name}")
for name in ("clear_single_1:", "clear_direct_12:", "clear_max_140:"):
    if name not in inode_clear_results:
        raise SystemExit(f"inode clear benchmark missing {name}")
for name in ("read_direct_12:", "read_indirect_1:", "read_indirect_128:",
             "read_max_140:", "write_indirect_8:"):
    if name not in inode_map_results:
        raise SystemExit(f"inode mapping benchmark missing {name}")
for name in ("lookup_direct12_tail:", "lookup_indirect32_tail:",
             "lookup_indirect140_tail:", "lookup_indirect140_miss:"):
    if name not in inode_directory_results:
        raise SystemExit(f"directory mapping benchmark missing {name}")
required = ["init", "alloc", "sync", "touch", "share", "small_file",
            "large_file", "dir"]
if not cache.rstrip().endswith(
        "(info) OK: 14 non-pressure tests passed; parallel tests not run."):
    raise SystemExit("cache_test non-pressure subset did not report 14 passed tests")
if "(error)" in inode or "(fatal)" in inode:
    raise SystemExit("inode_test emitted error/fatal output")
for name in required:
    if f'(info) "{name}" passed.' not in inode:
        raise SystemExit(f"inode_test missing {name}")
PY

rm -rf build
cmake -S . -B build -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0
cmake --build build --target libc -j4 > docs/logs/libc-build.log 2>&1
cmake --build build --target image -j4 > docs/logs/final-build.log 2>&1
QTEST_EXTENSIONS=0 QTEST_GUEST_LOG=docs/logs/final-regression-native.log \
    python3 docs/tools/qtests.py > docs/logs/final-qtests-output.log 2>&1

python3 - <<'PY'
from pathlib import Path
out = Path("docs/logs/final-qtests-output.log").read_text()
guest = Path("docs/logs/final-regression-native.log").read_text(errors="replace")
if "dup3 test ok" not in guest or "usertests: all tests succeeded" not in guest:
    raise SystemExit("dup3 user test did not pass in QEMU")
# The optional device-file test must observe the typed payload twice: once as
# UART echo and once as bytes returned by cat through the console inode.
if guest.count("console-read-payload") < 2:
    raise SystemExit("console device-file read did not return input")
for marker in ("USERTESTS: OK", "MMAPTEST: OK", "SHELL_IO: OK",
               "CONSOLE_EOF: OK", "FILESYSTEM_SMOKE: OK", "DEVICE_FILE: OK"):
    if marker not in out:
        raise SystemExit(f"final regression missing {marker}")
Path("docs/logs/final-regression-summary.log").write_text(
    "USERTESTS: OK\nMMAPTEST: OK\nSHELL_IO: OK\nCONSOLE_EOF: OK\n"
    "FILESYSTEM_SMOKE: OK\nDEVICE_FILE: OK\n")
PY

printf 'USERTESTS: OK\nMMAPTEST: OK\nSHELL_IO: OK\nCONSOLE_EOF: OK\nFILESYSTEM_SMOKE: OK\nDEVICE_FILE: OK\n'
