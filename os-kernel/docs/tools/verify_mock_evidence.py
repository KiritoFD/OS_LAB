#!/usr/bin/env python3
"""Validate host Mock summaries without promoting them to guest evidence."""

import argparse
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("cache", type=Path)
    parser.add_argument("inode", type=Path)
    parser.add_argument("crash", type=Path)
    args = parser.parse_args()
    cache = args.cache.read_text(encoding="utf-8", errors="replace")
    inode = args.inode.read_text(encoding="utf-8", errors="replace")
    crash = args.crash.read_text(encoding="utf-8", errors="replace")
    if not cache.rstrip().endswith("(info) OK: 23 tests passed."):
        raise SystemExit("host cache Mock did not report 23/23")
    required = ("init", "alloc", "sync", "touch", "share", "small_file",
                "large_file", "dir")
    missing = [name for name in required if f'(info) "{name}" passed.' not in inode]
    if missing:
        raise SystemExit("host inode Mock missing cases: " + ",".join(missing))
    if crash.count("checkpoint write ") != 22 or "cache_crash_test: OK" not in crash:
        raise SystemExit("host cache crash Mock did not verify 22/22 cut points")
    print("HOST_MOCK_EVIDENCE cache=23/23 inode=8/8 crash=22/22")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
