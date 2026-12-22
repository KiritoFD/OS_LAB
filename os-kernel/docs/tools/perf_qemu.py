#!/usr/bin/env python3
"""Run paired real-QEMU I/O measurements and preserve raw transcripts."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys


MEASUREMENT = re.compile(
    rb"\[Test\] (Read|Write) \d+B \([^)]*\), time: (\d+) cycles,"
)


def run_once(driver, build, output, label, run_number):
    guest = output / f"{label}-{run_number:02d}.guest.log"
    host = output / f"{label}-{run_number:02d}.host.log"
    env = os.environ.copy()
    env.update({
        "OS_BUILD": str(build),
        "QTEST_EXTENSIONS": "0",
        "QTEST_BOOT_TIMEOUT": "180",
        "QTEST_COMMAND_TIMEOUT": "180",
        "QTEST_GUEST_LOG": str(guest),
        "QTEST_CPUS": "4",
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
        values[kind.decode().lower()] = int(cycles)
    if set(values) != {"read", "write"}:
        raise RuntimeError(f"{label} run {run_number} lacks read/write timing: {guest}")
    return values


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline-build", type=Path, required=True)
    parser.add_argument("--candidate-build", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--runs", type=int, default=5)
    args = parser.parse_args()
    if args.runs <= 0:
        raise SystemExit("--runs must be positive")

    root = Path(__file__).resolve().parents[2]
    driver = root / "docs" / "tools" / "qtests.py"
    args.output_dir.mkdir(parents=True, exist_ok=True)
    records = []
    for run in range(1, args.runs + 1):
        order = (("candidate", args.candidate_build), ("baseline", args.baseline_build)) \
            if run % 2 == 0 else \
            (("baseline", args.baseline_build), ("candidate", args.candidate_build))
        pair = {"run": run}
        for label, build in order:
            pair[label] = run_once(driver, build, args.output_dir, label, run)
        records.append(pair)
        print(json.dumps(pair, sort_keys=True), flush=True)

    summary = {
        "runs": records,
        "baseline_build": str(args.baseline_build),
        "candidate_build": str(args.candidate_build),
        "cpu": 4,
        "qemu_extensions": False,
    }
    (args.output_dir / "summary.json").write_text(
        json.dumps(summary, indent=2) + "\n", encoding="utf-8"
    )


if __name__ == "__main__":
    main()
