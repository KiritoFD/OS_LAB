#!/usr/bin/env bash
set -euo pipefail

# Usage: cache_pool_repeat.sh TEST_BINARY [RUNS]
TEST_BINARY="${1:?test binary required}"
RUNS="${2:-20}"
test -x "$TEST_BINARY"

: > /tmp/cache-pool-repeat.log
for ((run = 1; run <= RUNS; run++)); do
    output="$(env UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 "$TEST_BINARY")"
    printf 'run=%d %s\n' "$run" "$output" | tee -a /tmp/cache-pool-repeat.log
done
printf 'runs=%d failures=0\n' "$RUNS" | tee -a /tmp/cache-pool-repeat.log
