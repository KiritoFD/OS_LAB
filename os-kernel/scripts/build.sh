#!/usr/bin/env bash
# Build the AArch64 kernel, static user programs and bootable raw image.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
JOBS="${JOBS:-4}"
EXTENDED_IMAGE="${OS_LAB_EXTENDED_IMAGE:-OFF}"
"$ROOT/scripts/setup-wsl.sh"
cmake -S "$ROOT" -B "$BUILD" -G Ninja \
    -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0 \
    -DOS_LAB_EXTENDED_IMAGE="$EXTENDED_IMAGE"
# libc is intentionally explicit: a clean checkout has no generated musl libs.
cmake --build "$BUILD" --target libc -j"$JOBS"
cmake --build "$BUILD" --target image -j"$JOBS"
printf 'Image: %s/boot/sd.img\n' "$BUILD"
