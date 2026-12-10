#!/usr/bin/env bash
set -euo pipefail

# Usage: inode_directory_ubsan.sh BUILD_DIRECTORY
BUILD="${1:?build directory required}"
cd "$BUILD"
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

{
    echo 'UBSAN_FLAGS=-fsanitize=undefined -fno-sanitize-recover=all'
    echo '=== inode_directory_test ==='
    ./inode_directory_test
    echo '=== inode_lookup_test ==='
    ./inode_lookup_test
    echo '=== inode_map_test ==='
    ./inode_map_test
    echo '=== inode_test ==='
    ./inode_test
    echo '=== file_io_test ==='
    ./file_io_test
    echo '=== cache_crash_test ==='
    ./cache_crash_test
    echo '=== cache_test ==='
    ./cache_test
    echo '=== inode_directory_bench ==='
    ./inode_directory_bench
    echo 'UBSAN_EXIT=0'
} > inode-directory-ubsan.log 2>&1
