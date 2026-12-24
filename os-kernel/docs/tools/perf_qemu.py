#!/usr/bin/env python3
"""Run paired real-QEMU I/O measurements and preserve raw transcripts."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys


MEASUREMENT = re.compile(
    rb"\[Test\] (Read|Write) \d+B \([^)]*\), time: (\d+) cycles,"
)
FAMILY_TIME = re.compile(
    rb"QTEST_FAMILY_TIME family=(\S+) seconds=([0-9]+\.[0-9]+)"
)
FAMILIES = ("course", "fs", "io", "pipe", "proc", "pressure", "vm")


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_once(build, output, label, run_number, commit, driver):
    if not driver.is_file():
        raise RuntimeError(f"qtests.py is missing beside build: {driver}")
    guest = output / f"{label}-{run_number:02d}.guest.log"
    host = output / f"{label}-{run_number:02d}.host.log"
    env = os.environ.copy()
    env.update({
        "OS_BUILD": str(build),
        "QTEST_EXTENSIONS": "1",
        "QTEST_FAULT_INJECTION": "0",
        "QTEST_PROC_TESTS": "1",
        "QTEST_REQUIRE_RMDIR": "0" if label == "baseline" else "1",
        "QTEST_BOOT_TIMEOUT": "180",
        "QTEST_COMMAND_TIMEOUT": "180",
        "QTEST_GUEST_LOG": str(guest),
        "QTEST_CPUS": "4",
        "VERIFY_COMMIT": commit,
    })
    with host.open("wb") as log:
        result = subprocess.run(
            [sys.executable, str(driver)],
            cwd=driver.parents[2],
            env=env,
            stdout=log,
            stderr=subprocess.STDOUT,
            check=False,
        )
    if result.returncode != 0:
        raise RuntimeError(f"{label} run {run_number} failed: {host}")
    values = {}
    for kind, cycles in MEASUREMENT.findall(guest.read_bytes()):
        values[f"disk_{kind.decode().lower()}_cycles"] = int(cycles)
    if set(values) != {"disk_read_cycles", "disk_write_cycles"}:
        raise RuntimeError(f"{label} run {run_number} lacks read/write timing: {guest}")
    family_times = {
        family.decode(): float(seconds)
        for family, seconds in FAMILY_TIME.findall(host.read_bytes())
    }
    missing = set(FAMILIES) - family_times.keys()
    if missing:
        raise RuntimeError(
            f"{label} run {run_number} lacks family timings {sorted(missing)}: {host}"
        )
    values.update({f"family_{name}_seconds": family_times[name]
                   for name in FAMILIES})
    return values


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline-build", type=Path, required=True)
    parser.add_argument("--candidate-build", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--baseline-commit", default="unrecorded")
    parser.add_argument("--candidate-commit", default="unrecorded")
    parser.add_argument("--driver", type=Path,
                        help="common qtests.py harness from the candidate tree")
    args = parser.parse_args()
    if args.runs <= 0:
        raise SystemExit("--runs must be positive")

    root = Path(__file__).resolve().parents[2]
    driver = args.driver or (args.candidate_build.parent / "docs" /
                             "tools" / "qtests.py")
    if not driver.is_file():
        raise SystemExit(f"qtests.py harness is missing: {driver}")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    records = []
    for run in range(1, args.runs + 1):
        order = (("candidate", args.candidate_build), ("baseline", args.baseline_build)) \
            if run % 2 == 0 else \
            (("baseline", args.baseline_build), ("candidate", args.candidate_build))
        pair = {"run": run}
        for label, build in order:
            commit = getattr(args, f"{label}_commit")
            pair[label] = run_once(
                build, args.output_dir, label, run, commit, driver
            )
        records.append(pair)
        print(json.dumps(pair, sort_keys=True), flush=True)

    metrics = sorted(records[0]["baseline"])
    medians = {
        label: {
            metric: statistics.median(pair[label][metric] for pair in records)
            for metric in metrics
        }
        for label in ("baseline", "candidate")
    }
    changes = {
        metric: 100.0 * (medians["candidate"][metric] /
                         medians["baseline"][metric] - 1.0)
        for metric in metrics
    }
    summary = {
        "runs": records,
        "baseline_build": str(args.baseline_build),
        "candidate_build": str(args.candidate_build),
        "baseline_commit": args.baseline_commit,
        "candidate_commit": args.candidate_commit,
        "baseline_image_sha256": sha256(args.baseline_build / "boot/sd.img"),
        "candidate_image_sha256": sha256(args.candidate_build / "boot/sd.img"),
        "medians": medians,
        "candidate_change_percent": changes,
        "cpu": 4,
        "qemu_extensions": True,
        "fault_injection": False,
        "process_tests": True,
    }
    (args.output_dir / "summary.json").write_text(
        json.dumps(summary, indent=2) + "\n", encoding="utf-8"
    )


if __name__ == "__main__":
    main()
