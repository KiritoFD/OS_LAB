#!/usr/bin/env python3
"""Summarize global file-table allocation A/B latency."""
import re
import statistics
import sys
from pathlib import Path

if len(sys.argv) != 2:
    raise SystemExit("usage: file_table_analyze.py AB_LOG")

text = Path(sys.argv[1]).read_text()
values = {}
current = None
result_re = re.compile(
    r"(file_alloc_(?:steady|tail_32768|tail_65535)): "
    r"([\d.]+) ms, ([\d.]+) us/op, operations=(\d+)"
)
for line in text.splitlines():
    variant = re.match(r"round=(\d+) variant=(\w+)", line)
    if variant:
        current = (int(variant.group(1)), variant.group(2))
        continue
    result = result_re.match(line)
    if result and current is not None:
        name, _ms, us, operations = result.groups()
        values.setdefault((current[1], name), []).append(float(us))
        expected = {"file_alloc_steady": 1000000,
                    "file_alloc_tail_32768": 10000,
                    "file_alloc_tail_65535": 2000}[name]
        if int(operations) != expected:
            raise SystemExit(f"unexpected operation count for {name}: {operations}")

for name in ("file_alloc_steady", "file_alloc_tail_32768",
             "file_alloc_tail_65535"):
    baseline = values.get(("baseline", name), [])
    optimized = values.get(("optimized", name), [])
    if len(baseline) != len(optimized) or len(baseline) < 5:
        raise SystemExit(f"incomplete A/B samples for {name}: "
                         f"baseline={len(baseline)} optimized={len(optimized)}")
    b = statistics.median(baseline)
    o = statistics.median(optimized)
    print(f"{name}: baseline_median={b:.3f} optimized_median={o:.3f} us/op "
          f"change={(o / b - 1) * 100:+.2f}% "
          f"baseline={baseline} optimized={optimized}")
