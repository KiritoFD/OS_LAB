#!/usr/bin/env python3
"""Summarize selector-only and integrated allocator A/B logs."""
import re
import statistics
import sys
from pathlib import Path

if len(sys.argv) != 2:
    raise SystemExit("usage: slab_selector_analyze.py RESULT_DIRECTORY")

root = Path(sys.argv[1])
selector = re.compile(
    r"slab_selector_cycles workload=(\w+) rounds=100000 "
    r"loop_median=(\d+) clz_median=(\d+)"
)
alloc = re.compile(r"workload=alloc_free_kalloc_test_mix rounds=100 median=(\d+)")
values = {}
alloc_values = {"loop": [], "clz": []}
for round_no in range(1, 6):
    for variant in ("loop", "clz"):
        text = (root / f"round-{round_no}-{variant}.log").read_text()
        for workload, loop_cycles, clz_cycles in selector.findall(text):
            values.setdefault((variant, workload), []).append(
                int(loop_cycles if variant == "loop" else clz_cycles))
        match = alloc.search(text)
        if match is None:
            raise SystemExit(f"missing allocator result: round={round_no} {variant}")
        alloc_values[variant].append(int(match.group(1)))

for workload in ("short", "mixed", "large", "common"):
    loop = statistics.median(values[("loop", workload)])
    clz = statistics.median(values[("clz", workload)])
    print(f"{workload}: loop_median={loop:.0f} clz_median={clz:.0f} "
          f"change={(clz / loop - 1) * 100:+.2f}%")
loop = statistics.median(alloc_values["loop"])
clz = statistics.median(alloc_values["clz"])
paired = [(b / a - 1) * 100 for a, b in
          zip(alloc_values["loop"], alloc_values["clz"])]
print(f"alloc_free_kalloc_test_mix: loop={alloc_values['loop']} "
      f"clz={alloc_values['clz']} medians={loop:.0f}/{clz:.0f} "
      f"paired_change={paired}")
