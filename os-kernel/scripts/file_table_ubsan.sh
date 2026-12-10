#!/usr/bin/env bash
set -euo pipefail

# Usage: file_table_ubsan.sh BUILD_DIRECTORY
BUILD="${1:?build directory required}"
cd "$BUILD"
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

{
    echo 'UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all'
    echo '=== file_table_test ==='
    ./file_table_test
    echo '=== file_io_test ==='
    ./file_io_test
    echo '=== inode_test ==='
    ./inode_test
    echo '=== cache_test ==='
    ./cache_test
    echo '=== cache_crash_test ==='
    ./cache_crash_test
    echo '=== cache_handoff_test ==='
    ./cache_handoff_test
    echo '=== file_table_bench ==='
    ./file_table_bench
    echo 'UBSAN_EXIT=0'
} > file-table-ubsan.log 2>&1
