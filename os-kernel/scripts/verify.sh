#!/usr/bin/env bash
# Run all gates serially. Raw images must never be shared by parallel QEMU VMs.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
# verify_all.sh expects libc and the image to exist; build them explicitly so
# the public entry point also works on a fresh checkout.
BUILD_DIR="$BUILD" "$ROOT/scripts/build.sh"
exec bash "$ROOT/docs/tools/verify_all.sh" "$ROOT"
