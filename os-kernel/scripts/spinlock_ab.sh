#!/usr/bin/env bash
set -euo pipefail

# Usage: spinlock_ab.sh BASELINE_BINARY OPTIMIZED_BINARY [RUNS]
BASELINE="${1:?baseline binary required}"
OPTIMIZED="${2:?optimized binary required}"
RUNS="${3:-9}"
test -x "$BASELINE"
test -x "$OPTIMIZED"
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

for ((round = 1; round <= RUNS; round++)); do
    if ((round % 2)); then
        order=(baseline optimized)
    else
        order=(optimized baseline)
    fi
    for variant in "${order[@]}"; do
        printf 'round=%s variant=%s\n' "$round" "$variant"
        if [[ "$variant" == baseline ]]; then
            "$BASELINE"
        else
            "$OPTIMIZED"
        fi
    done
done
