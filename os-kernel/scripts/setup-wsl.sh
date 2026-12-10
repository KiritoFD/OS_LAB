#!/usr/bin/env bash
# Check the native Ubuntu/WSL toolchain, optionally installing missing packages.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INSTALL=0
case "${1:-}" in
    "") ;;
    --install) INSTALL=1 ;;
    *) printf 'Usage: %s [--install]\n' "$0" >&2; exit 2 ;;
esac

packages=(build-essential cmake ninja-build git python3 qemu-system-arm
          dosfstools mtools gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu)
missing=()
for package in "${packages[@]}"; do
    if ! dpkg-query -W -f='${Status}' "$package" 2>/dev/null |
        grep -q 'install ok installed'; then
        missing+=("$package")
    fi
done

if ((${#missing[@]})); then
    printf 'Missing packages: %s\n' "${missing[*]}"
    if ((!INSTALL)); then
        printf 'Re-run with --install to install them (requires sudo).\n' >&2
        exit 1
    fi
    sudo apt-get update
    sudo apt-get install -y "${missing[@]}"
fi

for tool in cc c++ make cmake ninja python3 qemu-system-aarch64 \
            aarch64-linux-gnu-gcc mkfs.vfat mcopy sfdisk dd git flock; do
    command -v "$tool" >/dev/null || { printf 'Missing tool: %s\n' "$tool" >&2; exit 1; }
done
[[ -f "$ROOT/musl/configure" ]] || { printf 'Vendored musl is missing.\n' >&2; exit 1; }

printf 'Toolchain OK. Next: %s/scripts/build.sh\n' "$ROOT"
