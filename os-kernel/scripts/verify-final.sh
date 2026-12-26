#!/usr/bin/env bash
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROFILE=quick
CPUS=4
RUNS=30
REUSE_RUNS=10
QTEST_DISABLE_PRESSURE=1
export QTEST_DISABLE_PRESSURE

while (($#)); do
    case "$1" in
    --profile) PROFILE="$2"; shift 2 ;;
    --cpus) CPUS="$2"; shift 2 ;;
    --runs) RUNS="$2"; shift 2 ;;
    --reuse-runs) REUSE_RUNS="$2"; shift 2 ;;
    *) printf 'unknown argument: %s\n' "$1" >&2; exit 2 ;;
    esac
done

case "$PROFILE" in quick|full|release) ;; *)
    printf 'profile must be quick, full, or release; stress is disabled by user request\n' >&2
    exit 2
    ;;
esac
case "$CPUS" in 1|2|4) ;; *) printf 'cpus must be 1, 2, or 4\n' >&2; exit 2 ;; esac

STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
EVIDENCE="$ROOT/docs/logs/final-verify/$STAMP-$PROFILE"
mkdir -p "$EVIDENCE"
COMMIT="${VERIFY_COMMIT:-$(git -C "$ROOT" rev-parse --verify HEAD 2>/dev/null || printf 'uncommitted-snapshot')}"
BASE_COMMIT="${VERIFY_BASE_COMMIT:-$COMMIT}"
printf 'PROFILE=%s\nCOMMIT=%s\nBASE_COMMIT=%s\nCPUS=%s\nDATE_UTC=%s\nPRESSURE_TESTS=DISABLED_BY_USER\n' \
    "$PROFILE" "$COMMIT" "$BASE_COMMIT" "$CPUS" "$STAMP" | tee "$EVIDENCE/run.meta"

run_stage() {
    local name="$1"
    shift
    printf 'STAGE_START name=%s command=' "$name" | tee -a "$EVIDENCE/run.meta"
    printf '%q ' "$@" | tee -a "$EVIDENCE/run.meta"
    printf '\n' | tee -a "$EVIDENCE/run.meta"
    if "$@" >"$EVIDENCE/$name.log" 2>&1; then
        printf 'STAGE_RESULT name=%s status=PASS log=%s\n' \
            "$name" "$EVIDENCE/$name.log" | tee -a "$EVIDENCE/run.meta"
    else
        local status=$?
        printf 'STAGE_RESULT name=%s status=FAIL exit=%s log=%s\n' \
            "$name" "$status" "$EVIDENCE/$name.log" | tee -a "$EVIDENCE/run.meta"
        tail -n 40 "$EVIDENCE/$name.log"
        return "$status"
    fi
}

run_host_checks() {
    run_stage delivery-audit python3 "$ROOT/scripts/audit.py" || return $?
    run_stage upstream-compare python3 "$ROOT/docs/tools/compare_upstream.py" || return $?
    run_stage harness-negative python3 "$ROOT/docs/tools/qtest_harness_selftest.py" || return $?
    run_stage image-capacity python3 "$ROOT/docs/tools/image_capacity_test.py" || return $?
    run_stage coverage-registry python3 -m json.tool \
        "$ROOT/docs/tools/final-test-cases.json" || return $?
}

EXTENDED_BUILD="$ROOT/build-final-release/final-extended"
EXTENDED_IMAGE="$EXTENDED_BUILD/boot/sd.img"
OFFICIAL_BUILD="$ROOT/build-final-release/official"
OFFICIAL_IMAGE="$OFFICIAL_BUILD/boot/sd.img"
PERF_BASELINE_BUILD="$ROOT/build-final-release/perf-baseline"

build_official_image() {
    run_stage official-configure cmake -S "$ROOT" -B "$OFFICIAL_BUILD" -G Ninja \
        -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0 \
        -DOS_LAB_EXTENDED_IMAGE=OFF -DOS_LAB_PROC_TESTS=OFF \
        -DOS_LAB_FAULT_INJECTION=OFF || return $?
    run_stage official-libc cmake --build "$OFFICIAL_BUILD" --target libc -j4 || return $?
    run_stage official-image cmake --build "$OFFICIAL_BUILD" --target image -j4 || return $?
}

run_official_guest() {
    OS_BUILD="$OFFICIAL_BUILD" QTEST_IMAGE="$OFFICIAL_IMAGE" QTEST_CPUS="$CPUS" \
        QTEST_EXTENSIONS=0 QTEST_PROC_TESTS=0 QTEST_FAULT_INJECTION=0 \
        QTEST_GUEST_LOG="$EVIDENCE/official-guest.log" \
        run_stage official-qemu python3 "$ROOT/docs/tools/qtests.py"
}

build_extended_image() {
    run_stage extended-configure cmake -S "$ROOT" -B "$EXTENDED_BUILD" -G Ninja \
        -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0 \
        -DOS_LAB_EXTENDED_IMAGE=ON -DOS_LAB_PROC_TESTS=ON \
        -DOS_LAB_FAULT_INJECTION=ON || return $?
    run_stage extended-libc cmake --build "$EXTENDED_BUILD" --target libc -j4 || return $?
    run_stage extended-image cmake --build "$EXTENDED_BUILD" --target image -j4 || return $?
}

run_qemu_repeat() {
    local runs="$1"
    local persistent="$2"
    local cpus="$3"
    local output="$EVIDENCE/qemu-runs-$runs-cpu$cpus-persistent$persistent"
    local timeout=360
    local cmd=(python3 "$ROOT/docs/tools/repeat_final.py" --runs "$runs"
        --cpus "$cpus" --output-dir "$output")
    cmd+=(--timeout "$timeout")
    if [[ "$persistent" == 1 ]]; then
        cmd+=(--persistent)
    fi
    OS_BUILD="$EXTENDED_BUILD" QTEST_BASE_IMAGE="$EXTENDED_IMAGE" \
        QTEST_EXTENSIONS=1 VERIFY_COMMIT="$COMMIT" VERIFY_BASE_COMMIT="$BASE_COMMIT" \
        QTEST_FAULT_INJECTION=1 QTEST_PROC_TESTS=1 \
        run_stage "qemu-runs-$runs-cpu$cpus-persistent$persistent" "${cmd[@]}"
}

run_host_checks || exit $?

if [[ "$PROFILE" == quick ]]; then
    build_extended_image || {
        printf 'QEMU_PROFILE status=BLOCKED reason=image-build-failed\n' \
            | tee -a "$EVIDENCE/run.meta"
        printf 'QEMU_STARTED=0\nIMAGE_BUILD_FAILED=1\n' \
            > "$EVIDENCE/qemu-blocked.log"
        exit 2
    }
    if [[ ! -f "$EXTENDED_IMAGE" ]]; then
        printf 'QEMU_PROFILE status=BLOCKED reason=no-bootable-image\n' \
            | tee -a "$EVIDENCE/run.meta"
        printf 'QEMU_STARTED=0\nIMAGE_MISSING=1\n' \
            > "$EVIDENCE/qemu-blocked.log"
        exit 2
    fi
    run_qemu_repeat 1 0 "$CPUS"
    exit $?
fi

if [[ "$PROFILE" == full || "$PROFILE" == release ]]; then
    if ! build_official_image || ! run_official_guest; then
        printf 'DEPENDENT_GATES status=BLOCKED reason=official-build-or-test-failed\n' \
            | tee "$EVIDENCE/dependent-gates-blocked.log"
        exit 1
    fi
    lab_logs="$EVIDENCE/lab-gates"
    for gate in 1 2 3; do
        lab_runs=1
        if [[ "$gate" == 1 ]]; then
            lab_runs=3
        fi
        OS_BUILD="$OFFICIAL_BUILD" OS_LOG_DIR="$lab_logs" \
            run_stage "lab$gate-serial" python3 "$ROOT/docs/tools/lab_gates.py" \
            --gate "$gate" --runs "$lab_runs" \
            --evidence-prefix "$lab_logs/lab$gate"
        if [[ $? -ne 0 ]]; then
            printf 'DEPENDENT_GATES status=BLOCKED reason=serial-gate-failed\n' \
                | tee "$EVIDENCE/dependent-gates-blocked.log"
            exit 1
        fi
    done
fi

if [[ "$PROFILE" == release ]]; then
    host_build="$ROOT/build-final-release/verify-host"
    run_stage host-fault-configure cmake -S "$ROOT/src/fs/test" -B "$host_build" \
        -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ || exit $?
    run_stage host-fault-build cmake --build "$host_build" \
        --target cache_test inode_test cache_crash_test inode_clear_test \
        inode_write_test file_io_test -j4 || exit $?
    run_stage host-cache-nonpressure stdbuf -oL "$host_build/cache_test" \
        --no-pressure || exit $?
    run_stage host-inode-test stdbuf -oL "$host_build/inode_test" || exit $?
    run_stage host-crash-injection "$host_build/cache_crash_test" || exit $?
    run_stage host-inode-clear stdbuf -oL "$host_build/inode_clear_test" || exit $?
    run_stage host-shared-writeback-budget stdbuf -oL \
        "$host_build/inode_write_test" || exit $?
    run_stage host-file-io stdbuf -oL "$host_build/file_io_test" || exit $?
    printf 'HOST_CACHE_PRESSURE status=NOT_RUN reason=user-requested-pressure-disable\n' \
        | tee "$EVIDENCE/host-cache-pressure-not-run.log"
    run_stage host-mock-evidence python3 "$ROOT/docs/tools/verify_mock_evidence.py" \
        --no-pressure "$EVIDENCE/host-cache-nonpressure.log" \
        "$EVIDENCE/host-inode-test.log" "$EVIDENCE/host-crash-injection.log" || exit $?
    build_extended_image || {
        printf 'RELEASE_PROFILE status=BLOCKED reason=extended-image-build-failed\n'
        exit 2
    }
    if [[ ! -f "$EXTENDED_IMAGE" ]]; then
        printf 'RELEASE_PROFILE status=BLOCKED reason=no-bootable-image\n'
        exit 2
    fi
    run_stage guest-crash-cuts python3 "$ROOT/docs/tools/g06_crash_qemu.py" \
        --build "$EXTENDED_BUILD" \
        --output-dir "$EVIDENCE/guest-crash-cuts" --cuts 10 --cpus 1 || exit $?
    run_stage guest-rename-crash-cuts python3 "$ROOT/docs/tools/g06_crash_qemu.py" \
        --build "$EXTENDED_BUILD" \
        --output-dir "$EVIDENCE/guest-rename-crash-cuts" \
        --operation rename --cuts 20 --cpus 1 || exit $?
    run_stage guest-rename-file-crash-cuts python3 "$ROOT/docs/tools/g06_crash_qemu.py" \
        --build "$EXTENDED_BUILD" \
        --output-dir "$EVIDENCE/guest-rename-file-crash-cuts" \
        --operation rename-file --cuts 20 --cpus 1 || exit $?
    for operation in rename-indirect rename-empty namespace-create namespace-unlink namespace-link namespace-truncate; do
        run_stage "guest-$operation-crash-cuts" python3 "$ROOT/docs/tools/g06_crash_qemu.py" \
            --build "$EXTENDED_BUILD" \
            --output-dir "$EVIDENCE/guest-$operation-crash-cuts" \
            --operation "$operation" --cuts 20 --cpus 1 || exit $?
    done
    run_stage perf-baseline-configure cmake -S "$ROOT" -B "$PERF_BASELINE_BUILD" \
        -G Ninja -DHAS_NO_OUTLINE_ATOMICS=ON -DOS_LAB_GATE=0 \
        -DOS_LAB_EXTENDED_IMAGE=ON -DOS_LAB_PROC_TESTS=ON \
        -DOS_LAB_OPT_LEVEL=-O1 || exit $?
    run_stage perf-baseline-libc cmake --build "$PERF_BASELINE_BUILD" \
        --target libc -j4 || exit $?
    run_stage perf-baseline-image cmake --build "$PERF_BASELINE_BUILD" \
        --target image -j4 || exit $?
    run_stage perf-qemu-ab python3 "$ROOT/docs/tools/perf_qemu.py" \
        --baseline-build "$PERF_BASELINE_BUILD" \
        --candidate-build "$EXTENDED_BUILD" \
        --driver "$ROOT/docs/tools/qtests.py" \
        --baseline-commit "${COMMIT}-O1" --candidate-commit "$COMMIT" \
        --output-dir "$EVIDENCE/perf-qemu-ab" --runs 5 || exit $?
    run_qemu_repeat 1 0 1 || exit $?
    run_qemu_repeat 1 0 2 || exit $?
    run_qemu_repeat "$RUNS" 0 4 || exit $?
    run_qemu_repeat "$REUSE_RUNS" 1 4 || exit $?
    printf 'G10 status=NOT_RUN reason=user-requested-pressure-disable\n' \
        | tee "$EVIDENCE/mixed-pressure-not-run.log"
    printf 'RELEASE_PROFILE status=PARTIAL core-matrices=complete performance=measured pressure=NOT_RUN\n'
    exit 3
fi

printf 'FULL_PROFILE status=BLOCKED reason=full-D-matrix-and-Bonus-implementation-incomplete\n'
exit 3
