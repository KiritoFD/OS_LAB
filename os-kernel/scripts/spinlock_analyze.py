#!/usr/bin/env python3
"""Summarize real spinlock A/B latency and reject incomplete evidence."""
import re
import statistics
import sys
from pathlib import Path

if len(sys.argv) != 2:
    raise SystemExit("usage: spinlock_analyze.py AB_LOG")

text = Path(sys.argv[1]).read_text()
values = {}
current = None
rounds = {"baseline": set(), "optimized": set()}
result_re = re.compile(
    r"(spinlock_(?:steady|held|contended)): ([\d.]+) ns/op, operations=(\d+)"
)
for line in text.splitlines():
    variant = re.match(r"round=(\d+) variant=(\w+)", line)
    if variant:
        current = (int(variant.group(1)), variant.group(2))
        continue
    result = result_re.match(line)
    if result and current is not None:
        name, ns, operations = result.groups()
        rounds[current[1]].add(current[0])
        values.setdefault((current[1], name), []).append(float(ns))
        expected = {"spinlock_steady": 10000000,
                    "spinlock_held": 1000000,
                    "spinlock_contended": 400000}[name]
        if int(operations) != expected:
            raise SystemExit(f"unexpected operation count for {name}: {operations}")
if rounds["baseline"] != rounds["optimized"] or len(rounds["baseline"]) != 9:
    raise SystemExit(f"expected nine paired rounds: {rounds}")

for name in ("spinlock_steady", "spinlock_held", "spinlock_contended"):
    baseline = values.get(("baseline", name), [])
    optimized = values.get(("optimized", name), [])
    if len(baseline) != 9 or len(optimized) != 9:
        raise SystemExit(f"incomplete A/B samples for {name}: "
                         f"baseline={len(baseline)} optimized={len(optimized)}")
    b = statistics.median(baseline)
    o = statistics.median(optimized)
    print(f"{name}: baseline_median={b:.3f} optimized_median={o:.3f} ns/op "
          f"change={(o / b - 1) * 100:+.2f}% "
          f"baseline={baseline} optimized={optimized}")
