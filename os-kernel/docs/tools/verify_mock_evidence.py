#!/usr/bin/env python3
"""Validate host Mock summaries without promoting them to guest evidence."""

import argparse
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("cache", type=Path)
    parser.add_argument("inode", type=Path)
    parser.add_argument("crash", type=Path)
    parser.add_argument("--no-pressure", action="store_true")
    args = parser.parse_args()
    cache = args.cache.read_text(encoding="utf-8", errors="replace")
    inode = args.inode.read_text(encoding="utf-8", errors="replace")
    crash = args.crash.read_text(encoding="utf-8", errors="replace")
    cache_marker = (
        "(info) OK: 14 non-pressure tests passed; parallel tests not run."
        if args.no_pressure else "(info) OK: 23 tests passed."
    )
    if not cache.rstrip().endswith(cache_marker):
        raise SystemExit("host cache Mock summary did not match the selected mode")
    required = ("init", "alloc", "sync", "touch", "share", "small_file",
                "large_file", "dir")
    missing = [name for name in required if f'(info) "{name}" passed.' not in inode]
    if missing:
        raise SystemExit("host inode Mock missing cases: " + ",".join(missing))
    if crash.count("checkpoint write ") != 22 or "cache_crash_test: OK" not in crash:
        raise SystemExit("host cache crash Mock did not verify 22/22 cut points")
    cache_summary = (
        "cache=14/14-nonpressure parallel=NOT_RUN"
        if args.no_pressure else "cache=23/23"
    )
    print(f"HOST_MOCK_EVIDENCE {cache_summary} inode=8/8 crash=22/22")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
