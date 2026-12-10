#!/usr/bin/env bash
# Serialize QEMU access to the writable raw image.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
cmake --build "$BUILD" --target image -j"${JOBS:-4}"
mkdir -p "$BUILD"
exec flock "$BUILD/qemu.lock" cmake --build "$BUILD" --target qemu
