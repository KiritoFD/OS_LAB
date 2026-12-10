#!/usr/bin/env bash
set -euo pipefail

# Usage: inode_write_repeat.sh TEST_BINARY [RUNS]
TEST_BINARY="${1:?test binary required}"
RUNS="${2:-20}"
test -x "$TEST_BINARY"

: > /tmp/inode-write-repeat.log
for ((run = 1; run <= RUNS; run++)); do
    output="$("$TEST_BINARY")"
    printf 'run=%d %s\n' "$run" "$output" | tee -a /tmp/inode-write-repeat.log
done
printf 'runs=%d failures=0\n' "$RUNS" | tee -a /tmp/inode-write-repeat.log
