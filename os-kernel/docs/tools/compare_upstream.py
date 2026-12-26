#!/usr/bin/env python3
"""Compare submitted course tests with frozen upstream Final blobs."""

from __future__ import annotations

import argparse
import difflib
import hashlib
import json
from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[2]
SNAPSHOT = ROOT / "docs/tools/upstream/final"
FILES = (
    "src/user/usertests/main.c",
    "src/user/mmaptest/main.c",
    "src/user/CMakeLists.txt",
    "boot/CMakeLists.txt",
)
UPSTREAM_COMMIT = "1715f9b9df06add448bc58c4ab37def818a3d296"
MANIFEST = SNAPSHOT.parent / "manifest.json"
SNAPSHOT_INVALID = False


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def normalized(data: bytes) -> bytes:
    return data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")


def compare(path: str) -> bool:
    global SNAPSHOT_INVALID
    upstream_path = SNAPSHOT / path
    current_path = ROOT / path
    if not upstream_path.is_file():
        print(f"MISSING_SNAPSHOT path={path}")
        return False
    if not current_path.is_file():
        print(f"MISSING_CURRENT path={path}")
        return False
    upstream = upstream_path.read_bytes()
    current = current_path.read_bytes()
    same = normalized(upstream) == normalized(current)
    expected = MANIFEST_DATA["files"].get(path)
    # The frozen manifest hashes Git blob bytes. Windows worktrees may check
    # out the same text with CRLF, so hash the same canonical bytes used by the
    # equality comparison instead of the platform-specific working-tree form.
    snapshot_ok = expected == digest(normalized(upstream))
    SNAPSHOT_INVALID |= not snapshot_ok
    print(
        f"COMPARE path={path} normalized_same={int(same)} "
        f"snapshot_sha256_ok={int(snapshot_ok)} expected_sha256={expected} "
        f"upstream_sha256={digest(upstream)} current_sha256={digest(current)}"
    )
    if not same:
        before = normalized(upstream).decode("utf-8", "replace").splitlines(keepends=True)
        after = normalized(current).decode("utf-8", "replace").splitlines(keepends=True)
        diff = difflib.unified_diff(
            before, after, fromfile=f"upstream/{path}", tofile=f"current/{path}"
        )
        sys.stdout.writelines(diff)
    return snapshot_ok and same


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--check",
        action="store_true",
        help="fail if any frozen upstream file differs from the current tree",
    )
    args = parser.parse_args()
    global MANIFEST_DATA
    MANIFEST_DATA = json.loads(MANIFEST.read_text(encoding="utf-8"))
    if MANIFEST_DATA["commit"] != UPSTREAM_COMMIT:
        raise SystemExit("upstream snapshot manifest commit mismatch")
    print(f"UPSTREAM_FINAL_COMMIT={UPSTREAM_COMMIT}")
    results = [compare(path) for path in FILES]
    different = sum(not result for result in results)
    print(f"UPSTREAM_COMPARE files={len(results)} different={different}")
    return int(SNAPSHOT_INVALID or (args.check and different != 0))


if __name__ == "__main__":
    raise SystemExit(main())
