#!/usr/bin/env bash
set -euo pipefail

# Usage: spinlock_build.sh SOURCE_TREE OUTPUT_DIRECTORY
# Builds the real common/spinlock.c, not the filesystem test's Mock lock.
SOURCE="${1:?source tree required}"
OUTPUT="${2:?output directory required}"
mkdir -p "$OUTPUT/include/aarch64"
# Shadow only the AArch64 header for the native build; both source trees keep
# their original architecture header unchanged.
cp "$SOURCE/src/fs/bench/spinlock_native_shim.h" \
    "$OUTPUT/include/aarch64/intrinsic.h"
FLAGS=(-O2 -g -Wall -Wextra -Werror -fno-omit-frame-pointer
       -fsanitize=undefined -fno-sanitize-recover=all)
gcc "${FLAGS[@]}" -I"$OUTPUT/include" -I"$SOURCE/src" \
    -c "$SOURCE/src/common/spinlock.c" -o "$OUTPUT/spinlock.o"
g++ "${FLAGS[@]}" -I"$SOURCE/src" "$SOURCE/src/fs/bench/spinlock_test.cpp" \
    "$OUTPUT/spinlock.o" -pthread -o "$OUTPUT/spinlock_test"
printf 'spinlock_build: source=%s output=%s\n' "$SOURCE" "$OUTPUT"
