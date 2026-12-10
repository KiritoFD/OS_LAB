#!/usr/bin/env python3
"""Summarize directory lookup A/B latency, ownership counts, and device I/O."""
import re
import statistics
import sys
from pathlib import Path

if len(sys.argv) != 2:
    raise SystemExit("usage: inode_directory_analyze.py AB_LOG")

text = Path(sys.argv[1]).read_text()
values = {}
counts = {}
ios = {}
current = None
result_re = re.compile(
    r"(lookup_(?:direct12|indirect32|indirect140)_(?:first|tail|miss)): "
    r"([\d.]+) ms, ([\d.]+) us/op, acquires=(\d+) releases=(\d+) "
    r"indirect=(\d+) reads=(\d+) writes=(\d+)"
)
for line in text.splitlines():
    variant = re.match(r"round=(\d+) variant=(\w+)", line)
    if variant:
        current = (int(variant.group(1)), variant.group(2))
        continue
    result = result_re.match(line)
    if result and current is not None:
        name, _ms, us, acquires, releases, indirect, reads, writes = result.groups()
        values.setdefault((current[1], name), []).append(float(us))
        counts.setdefault((current[1], name), set()).add(
            (int(acquires), int(releases), int(indirect)))
        ios.setdefault((name, "reads"), set()).add(int(reads))
        ios.setdefault((name, "writes"), set()).add(int(writes))

names = [f"lookup_{size}_{kind}"
         for size in ("direct12", "indirect32", "indirect140")
         for kind in ("first", "tail", "miss")]
for name in names:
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
    print(f"{name} ownership baseline={sorted(counts[('baseline', name)])} "
          f"optimized={sorted(counts[('optimized', name)])}")
for (name, kind), observed in sorted(ios.items()):
    print(f"{name} {kind}: {sorted(observed)}")
