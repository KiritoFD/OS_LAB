#!/usr/bin/env python3
"""Repeat the Final QEMU regression serially and preserve per-run evidence."""
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import re
import signal
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
BASE_MARKERS = (
    "USERTESTS: OK", "MMAPTEST: OK", "VM_BONUS: OK", "SHELL_IO: OK",
    "CONSOLE_EOF: OK", "FILESYSTEM_SMOKE: OK", "DEVICE_FILE: OK",
    "MSYNC_REBOOT: OK",
)
EXTENSION_MARKERS = (
    "EXTENSION_ABI: OK", "EXTENSION_FD: OK", "EXTENSION_PATH: OK",
    "EXTENSION_IO: OK", "EXTENSION_PIPE: OK",
    "EXTENSION_VM: OK", "EXTENSION_PROC: OK", "EXTENSION_EXEC: OK",
    "EXTENSION_COURSE: OK", "EXTENSION_FS: OK", "EXTENSION_POLL: OK",
    "EXTENSION_TOOLS: OK", "EXTENSION_PRESSURE: OK",
)
PERSISTENT_FS_STATS = re.compile(
    rb"PERSISTENT_FS_STATS stage=(\S+) blocks_total=(\d+) blocks_free=(\d+) "
    rb"inodes_total=(\d+) inodes_free=(\d+)"
)


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", type=int, default=30)
    parser.add_argument("--output-dir", type=Path,
                        default=ROOT / "docs/logs/final-repeat")
    parser.add_argument("--timeout", type=float, default=360)
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=4)
    parser.add_argument("--persistent", action="store_true",
                        help="reuse one private copy of the image across runs")
    return parser.parse_args()


def main():
    args = parse_args()
    if args.runs <= 0:
        raise SystemExit("--runs must be positive")
    build = Path(os.environ.get("OS_BUILD", ROOT / "build"))
    image = Path(os.environ.get("QTEST_BASE_IMAGE", build / "boot/sd.img"))
    if not image.is_file():
        raise SystemExit(f"bootable base image does not exist: {image}")
    build.mkdir(parents=True, exist_ok=True)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    qemu = os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64")
    qemu_version = subprocess.check_output([qemu, "--version"], text=True).splitlines()[0]
    extension_markers = os.environ.get("QTEST_EXTENSIONS", "1") == "1"
    markers = BASE_MARKERS + (EXTENSION_MARKERS if extension_markers else ())
    if os.environ.get("QTEST_DISABLE_PRESSURE", "1") == "1":
        markers = tuple(marker for marker in markers
                        if marker != "EXTENSION_PRESSURE: OK")
    if extension_markers and os.environ.get("QTEST_FAULT_INJECTION") == "1":
        markers += ("EXTENSION_OOM: OK",)
    if extension_markers and os.environ.get("QTEST_PROC_TESTS") == "1":
        markers += ("PROCTEST: OK",)

    failures = []
    persistent_baseline = None
    persistent_stats_consistent = None
    with (build / "qemu.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        persistent_image = None
        if args.persistent:
            fd, name = tempfile.mkstemp(prefix="persistent-", suffix=".img",
                                        dir=args.output_dir)
            os.close(fd)
            persistent_image = Path(name)
            shutil.copyfile(image, persistent_image)
            print(f"PERSISTENT_IMAGE sha256={sha256(persistent_image)}")
        for run in range(1, args.runs + 1):
            log_path = args.output_dir / f"run-{run:02d}.log"
            guest_path = args.output_dir / f"run-{run:02d}.guest.log"
            started = time.monotonic()
            run_image = persistent_image
            temporary_image = None
            if run_image is None:
                fd, name = tempfile.mkstemp(prefix=f"image-{run:02d}-",
                                            suffix=".img", dir=args.output_dir)
                os.close(fd)
                temporary_image = Path(name)
                shutil.copyfile(image, temporary_image)
                run_image = temporary_image
            image_before = sha256(run_image)
            try:
                environment = os.environ.copy()
                environment["QTEST_IMAGE"] = str(run_image.resolve())
                environment["QTEST_CPUS"] = str(args.cpus)
                environment["QTEST_PERSISTENT"] = "1" if args.persistent else "0"
                environment["QTEST_PERSISTENT_RUN"] = str(run)
                environment["QTEST_GUEST_LOG"] = str(guest_path.resolve())
                proc = subprocess.Popen(
                    [sys.executable, "docs/tools/qtests.py"],
                    cwd=ROOT,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    start_new_session=True,
                    env=environment,
                )
                try:
                    output, _ = proc.communicate(timeout=args.timeout)
                    rc = proc.returncode
                except subprocess.TimeoutExpired:
                    try:
                        os.killpg(proc.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    output, _ = proc.communicate()
                    output += b"\nREPEAT_TIMEOUT\n"
                    rc = 124
            except OSError as exc:
                output = f"REPEAT_LAUNCH_ERROR: {exc}\n".encode()
                rc = 125
            elapsed = time.monotonic() - started
            image_after = sha256(run_image)
            metadata = (
                f"RUN={run:02d} CPUS={args.cpus} PERSISTENT={int(args.persistent)}\n"
                f"COMMIT={os.environ.get('VERIFY_COMMIT', 'uncommitted-snapshot')}\n"
                f"BASE_COMMIT={os.environ.get('VERIFY_BASE_COMMIT', 'unknown')}\n"
                f"QEMU_VERSION={qemu_version}\n"
                "SEED=none\n"
                f"IMAGE_SOURCE={image}\nIMAGE_SHA256_BEFORE={image_before}\n"
                f"IMAGE_SHA256_AFTER={image_after}\nSECONDS={elapsed:.2f}\n"
                f"QTEST_EXIT={rc}\nGUEST_LOG={guest_path.name}\n\n"
            ).encode()
            log_path.write_bytes(metadata + output)
            missing = [marker for marker in markers
                       if marker.encode() not in metadata + output]
            if args.persistent and run >= 2:
                stats = {
                    stage.decode(): tuple(int(value) for value in values)
                    for stage, *values in PERSISTENT_FS_STATS.findall(output)
                    if stage == b"base"
                }
                if "base" not in stats:
                    missing.append("persistent-base-stats-missing")
                if run == 2:
                    persistent_baseline = stats
                    persistent_stats_consistent = bool(stats)
                    if not persistent_stats_consistent:
                        missing.append("persistent-filesystem-stats-missing")
                else:
                    matches = persistent_baseline is not None and \
                        stats == persistent_baseline
                    persistent_stats_consistent = bool(
                        persistent_stats_consistent and matches
                    )
                    if not matches:
                        missing.append("persistent-filesystem-stats-stable")
                print(f"PERSISTENT_STATS_CHECK run={run:02d} "
                      f"consistent={int(bool(persistent_stats_consistent))} "
                      f"stages={len(stats)}", flush=True)
            ok = rc == 0 and not missing
            print(f"run={run:02d} rc={rc} seconds={elapsed:.2f} "
                  f"ok={int(ok)} missing={','.join(missing) or '-'}", flush=True)
            if not ok:
                failures.append(run)
            if temporary_image is not None:
                temporary_image.unlink()

        persistent_hash_after = (
            sha256(persistent_image) if persistent_image is not None else "none"
        )
        if persistent_image is not None:
            persistent_image.unlink()

    summary = args.output_dir / "summary.txt"
    summary.write_text(
        f"runs={args.runs}\nfailures={failures}\ncpus={args.cpus}\n"
        f"persistent={int(args.persistent)}\ncommit="
        f"{os.environ.get('VERIFY_COMMIT', 'uncommitted-snapshot')}\n"
        f"base_commit={os.environ.get('VERIFY_BASE_COMMIT', 'unknown')}\n"
        f"qemu_version={qemu_version}\n"
        f"extensions={int(extension_markers)}\n"
        f"fault_injection={int(os.environ.get('QTEST_FAULT_INJECTION') == '1')}\n"
        f"proc_tests={int(os.environ.get('QTEST_PROC_TESTS') == '1')}\n"
        "persistent_stats_consistent="
        f"{int(bool(persistent_stats_consistent)) if args.persistent else 'none'}\n"
        f"persistent_image_final_sha256={persistent_hash_after}\n",
        encoding="utf-8",
    )
    print(f"SUMMARY runs={args.runs} failures={failures}", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
