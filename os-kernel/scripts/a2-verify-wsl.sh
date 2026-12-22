#!/usr/bin/env bash
set -euo pipefail
set -E
trap 'status=$?; echo "A2 verification failed (exit $status)"; for log in "$OUT"/*-build.log "$OUT"/*-libc.log; do if [[ -f "$log" ]]; then echo "--- $log"; tail -n 60 "$log"; fi; done; exit "$status"' ERR

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${A2_VERIFY_OUT:-/tmp/os-lab-proc-final-cef658a}"
mkdir -p "$OUT/source"
tar --exclude='./build' --exclude='./build-*' --exclude='./sd.img' \
    --exclude='./musl/config.mak' --exclude='./musl/dist' \
    --exclude='./musl/lib' --exclude='./musl/obj' \
    --exclude='./src/fs/test/build' -C "$SOURCE" -cf - . |
    tar -C "$OUT/source" -xf -

build_image() {
    local name="$1" gate="$2" proc_tests="$3" build="$OUT/build-$1"
    cmake -S "$OUT/source" -B "$build" -G Ninja \
        -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE="$gate" \
        -DOS_LAB_PROC_TESTS="$proc_tests" \
        -DOS_LAB_PROC_TEST_STATS_STUBS=ON \
        > "$OUT/$name-configure.log" 2>&1
    cmake --build "$build" --target libc -j4 > "$OUT/$name-libc.log" 2>&1
    if [[ ! -f "$build/musl-gcc.specs" &&
          -f "$OUT/build-course/musl-gcc.specs" ]]; then
        cp "$OUT/build-course/musl-gcc.specs" "$build/musl-gcc.specs"
    fi
    cmake --build "$build" --target image -j4 > "$OUT/$name-build.log" 2>&1
    sha256sum "$build/boot/sd.img" "$build/src/kernel8.elf" \
        > "$OUT/$name-hashes.log"
}

build_image course 0 OFF
build_image process 0 ON
build_image lab2 2 OFF

set +e
(cd "$OUT/source" && OS_BUILD="$OUT/build-course" \
    QTEST_GUEST_LOG="$OUT/official-qemu.log" \
    python3 docs/tools/qtests.py > "$OUT/official-qtests.log" 2>&1)
official_rc=$?
set -e

python3 "$OUT/source/docs/tools/a2_process_qemu.py" \
    --proc-build "$OUT/build-process" --lab2-build "$OUT/build-lab2" \
    --output "$OUT/owner-tests" --lab2-runs 20 \
    > "$OUT/owner-test-summary.log" 2>&1

{
    echo "A2 final WSL/QEMU verification"
    echo "Source commit: ${A2_SOURCE_COMMIT:-unknown}"
    echo "Clean course, process-probe and Lab2 image builds: PASS"
    echo "Official qtests exit: $official_rc"
    cat "$OUT/official-qtests.log"
    cat "$OUT/owner-test-summary.log"
    for name in course process lab2; do cat "$OUT/$name-hashes.log"; done
} > "$OUT/validation-summary.log"

LOGS="$SOURCE/docs/logs"
cp "$OUT/course-build.log" "$LOGS/proc-clean-build.log"
cp "$OUT/official-qemu.log" "$LOGS/proc-official-qemu.log"
cp "$OUT/official-qtests.log" "$LOGS/proc-qtests-markers.log"
cp "$OUT/owner-tests/proctest-qemu.log" "$LOGS/proctest-qemu.log"
cp "$OUT/owner-tests/lab2-summary.log" "$LOGS/proc-lab2-repeat.log"
cp "$OUT/owner-test-summary.log" "$LOGS/proc-owner-qemu-summary.log"
cp "$OUT/validation-summary.log" "$LOGS/proc-validation-summary.log"
echo "Evidence: $LOGS/proc-validation-summary.log"
