#!/usr/bin/env bash
set -euo pipefail

# Usage: cache_pool_ubsan.sh BUILD_DIRECTORY
BUILD="${1:?build directory required}"
cd "$BUILD"
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

{
    echo 'UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all'
    echo '=== cache_pool_test ==='
    ./cache_pool_test
    echo '=== cache_crash_test ==='
    ./cache_crash_test
    echo '=== inode_test ==='
    ./inode_test
    echo '=== cache_bench ==='
    ./cache_bench
    echo 'UBSAN_EXIT=0'
} > cache-pool-ubsan.log 2>&1
