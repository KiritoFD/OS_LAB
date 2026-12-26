#!/usr/bin/env python3
"""Check a cross-directory replacement and inode-scoped sync across two boots."""
import argparse
import os
from pathlib import Path
import shutil
import tempfile

from g06_crash_qemu import Guest
from qtest_protocol import image_digest, require_safe_transcript, verify_private_image


def boot(args, image, stage):
    guest = Guest(args.qemu, args.build, image, args.cpus)
    try:
        if not guest.pump(180, b"$ "):
            raise RuntimeError("shell did not start")
        if stage == "prepare":
            for cmd in (b"mkdir syncdir", b"echo old > syncdir/b", b"echo new > a",
                        b"mv a syncdir/b"):
                guest.send(cmd + b"\n", timeout=15)
            marker = b"BA3: synced, mappings still live"
            output = guest.send(b"piotest --sync-prepare\n",
                                (marker, b"piotest: failed", b"$ "), 30)
        else:
            if b"new" not in guest.send(b"cat syncdir/b\n", timeout=15).splitlines():
                raise RuntimeError("replacement bytes did not persist")
            if b"cat: cannot open a" not in guest.send(b"cat a\n", timeout=15).splitlines():
                raise RuntimeError("old name survived rename")
            marker = b"BA3: reboot verified fsync, fdatasync, private isolation and EOF OK"
            output = guest.send(b"piotest --sync-check\n", timeout=30)
        if marker not in output or b"piotest: failed" in output:
            raise RuntimeError(f"sync {stage} failed")
    finally:
        stderr = guest.kill()
        transcript = bytes(guest.output) + stderr
        (args.output_dir / f"{stage}.log").write_bytes(transcript)
        require_safe_transcript(transcript)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=2)
    parser.add_argument("--qemu", default=os.environ.get(
        "QEMU_SYSTEM_AARCH64", "qemu-system-aarch64"))
    args = parser.parse_args()
    args.build = args.build.resolve()
    base = args.build / "boot/sd.img"
    original = image_digest(base)
    args.output_dir.mkdir(parents=True, exist_ok=False)
    print(f"cpus={args.cpus} source={original}")
    with tempfile.TemporaryDirectory(dir=args.build) as tmp:
        image = Path(tmp) / "private.img"
        shutil.copyfile(base, image)
        expected = original
        for stage in ("prepare", "check"):
            before = verify_private_image(base, image, expected)
            boot(args, image, stage)
            expected = image_digest(image)
            if before == expected or image_digest(base) != original:
                raise RuntimeError("expected changes to the private disk only")
            print(f"stage={stage} before={before} after={expected}")
    print("SYNC_REBOOT: OK")


if __name__ == "__main__":
    main()
