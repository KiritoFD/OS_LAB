#!/usr/bin/env python3
"""Repeat the Final QEMU regression serially and preserve per-run evidence."""
import argparse
import fcntl
import os
from pathlib import Path
import signal
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
MARKERS = ("USERTESTS: OK", "MMAPTEST: OK", "SHELL_IO: OK", "CONSOLE_EOF: OK",
           "FILESYSTEM_SMOKE: OK", "DEVICE_FILE: OK", "GETDENTS64: OK",
           "POSITIONED_IO: OK", "TRUNCATE: OK", "FD_ROLLBACK: OK", "SYNC_FLAGS: OK",
           "GETCWD: OK", "LINKAT: OK", "RENAMEAT: OK", "FILE_SYNC: OK", "STATFS: OK")


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--runs", type=int, default=30)
    parser.add_argument("--output-dir", type=Path,
                        default=ROOT / "docs/logs/final-repeat")
    parser.add_argument("--timeout", type=float, default=360)
    return parser.parse_args()


def main():
    args = parse_args()
    if args.runs <= 0:
        raise SystemExit("--runs must be positive")
    build = Path(os.environ.get("OS_BUILD", ROOT / "build"))
    build.mkdir(parents=True, exist_ok=True)
    args.output_dir.mkdir(parents=True, exist_ok=True)

    failures = []
    with (build / "qemu.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        for run in range(1, args.runs + 1):
            log_path = args.output_dir / f"run-{run:02d}.log"
            started = time.monotonic()
            try:
                proc = subprocess.Popen(
                    [sys.executable, "docs/tools/qtests.py"],
                    cwd=ROOT,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    start_new_session=True,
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
            log_path.write_bytes(output)
            missing = [marker for marker in MARKERS
                       if marker.encode() not in output]
            ok = rc == 0 and not missing
            print(f"run={run:02d} rc={rc} seconds={elapsed:.2f} "
                  f"ok={int(ok)} missing={','.join(missing) or '-'}", flush=True)
            if not ok:
                failures.append(run)

    summary = args.output_dir / "summary.txt"
    summary.write_text(f"runs={args.runs}\nfailures={failures}\n", encoding="utf-8")
    print(f"SUMMARY runs={args.runs} failures={failures}", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
