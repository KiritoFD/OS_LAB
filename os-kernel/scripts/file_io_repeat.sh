#!/usr/bin/env bash
set -euo pipefail

ROOT="${1:-/root/OS_LAB}"
BUILD_DIR="${BUILD_DIR:-$ROOT/src/fs/test/build}"
RUNS="${RUNS:-20}"
cd "$BUILD_DIR"
for ((run = 1; run <= RUNS; run++)); do
    env UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./file_io_test
    printf 'run=%s file_io_test: OK\n' "$run"
done
printf 'runs=%s failures=0\n' "$RUNS"
