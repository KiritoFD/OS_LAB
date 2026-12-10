#!/usr/bin/env bash
set -euo pipefail

# Usage: inode_index_ab.sh BASELINE_ROOT OPTIMIZED_ROOT
# Both roots must contain the same inode_index_bench source and a built
# src/fs/test/build/inode_index_bench executable. QEMU is not used.
BASELINE="${1:?baseline root required}"
OPTIMIZED="${2:?optimized root required}"
BASE_BENCH="$BASELINE/src/fs/test/build/inode_index_bench"
OPT_BENCH="$OPTIMIZED/src/fs/test/build/inode_index_bench"
test -x "$BASE_BENCH"
test -x "$OPT_BENCH"

for round in 1 2 3 4 5; do
    if ((round % 2)); then
        order=(baseline optimized)
    else
        order=(optimized baseline)
    fi
    for variant in "${order[@]}"; do
        printf '=== round %s %s ===\n' "$round" "$variant"
        if [[ "$variant" == baseline ]]; then
            "$BASE_BENCH"
        else
            "$OPT_BENCH"
        fi
    done
done
