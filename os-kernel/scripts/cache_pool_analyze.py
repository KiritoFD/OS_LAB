#!/usr/bin/env python3
"""Summarize cache_pool A/B logs; optionally check an official test log."""
import re
import statistics
import sys
from pathlib import Path

if len(sys.argv) == 3 and sys.argv[2] == "--inspect":
    path = Path(sys.argv[1])
    text = path.read_text()
    print(f"{path}: lines={len(text.splitlines())}")
    print("\n".join(text.splitlines()[-12:]))
    if "cache_test" in path.name and "(info) OK: 23 tests passed." not in text:
        raise SystemExit("official cache test did not pass")
    raise SystemExit(0)

if len(sys.argv) != 2:
    raise SystemExit("usage: cache_pool_analyze.py AB_LOG")

text = Path(sys.argv[1]).read_text()
values = {}
ios = {}
for line in text.splitlines():
    variant = re.match(r"round=(\d+) variant=(\w+)", line)
    result = re.match(
        r"(txn_1block|txn_10blocks|hot_lookup): ([\d.]+) ms, ([\d.]+) us/op, reads=(\d+) writes=(\d+)",
        line,
    )
    if variant:
        current = (int(variant.group(1)), variant.group(2))
    elif result:
        name, ms, us, reads, writes = result.groups()
        values.setdefault((current[1], name), []).append(float(us))
        ios.setdefault((name, "reads"), set()).add(int(reads))
        ios.setdefault((name, "writes"), set()).add(int(writes))

for name in ("txn_1block", "txn_10blocks", "hot_lookup"):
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
for (name, kind), observed in sorted(ios.items()):
    print(f"{name} {kind}: {sorted(observed)}")
