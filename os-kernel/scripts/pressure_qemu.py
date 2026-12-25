#!/usr/bin/env python3
"""Run a bounded mixed guest workload and verify recovery afterwards.

The workload deliberately uses the real guest tools and test binaries.  It
never shares the release image: a private copy is made before QEMU starts.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import pty
import re
import select
import shutil
import signal
import subprocess
import sys
import time
import tty

TOOLS = Path(__file__).resolve().parents[1] / "docs/tools"
sys.path.insert(0, str(TOOLS))
from qtest_protocol import fatal_lines, require_guest_success

FAMILIES = json.loads((TOOLS / "final-test-cases.json").read_text())["families"]
DF_STATS = re.compile(rb"blocks: (\d+) total, (\d+) free.*inodes: (\d+) total, (\d+) free", re.S)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--seconds", type=int, default=7200)
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=4)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.seconds <= 0:
        raise SystemExit("--seconds must be positive")

    source_image = args.build / "boot/sd.img"
    if not source_image.is_file():
        raise SystemExit(f"missing image: {source_image}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    image = args.output.with_suffix(".img")
    shutil.copyfile(source_image, image)
    digest = hashlib.sha256()
    with image.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)

    master, slave = pty.openpty()
    tty.setraw(master)
    command = [
        os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64"),
        "-machine", "virt,gic-version=3", "-cpu", "cortex-a72",
        "-smp", str(args.cpus), "-m", "4096", "-display", "none",
        "-monitor", "none", "-serial", "stdio",
        "-global", "virtio-mmio.force-legacy=false",
        "-drive", f"file={image},if=none,format=raw,id=d0",
        "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
        "-kernel", "src/kernel8.elf",
    ]
    proc = subprocess.Popen(command, cwd=args.build, stdin=slave,
                            stdout=slave, stderr=subprocess.PIPE,
                            close_fds=True, start_new_session=True)
    os.close(slave)
    output = bytearray(
        f"COMMIT={os.environ.get('VERIFY_COMMIT', 'unrecorded')}\n"
        f"CPUS={args.cpus}\nSECONDS={args.seconds}\nIMAGE_SHA256={digest.hexdigest()}\n".encode()
    )
    args.output.write_bytes(b"")
    saved = 0

    def save():
        nonlocal saved
        with args.output.open("ab") as log:
            log.write(output[saved:])
        saved = len(output)

    save()

    def read_until(marker, timeout, offset=0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if marker in output[offset:]:
                return True
            if proc.poll() is not None:
                return False
            ready, _, _ = select.select([master], [], [], 0.1)
            if not ready:
                continue
            data = os.read(master, 65536)
            if not data:
                return False
            output.extend(data)
            save()
            if marker in output[offset:]:
                return True
        return False

    def run_guest(command_text):
        start = len(output)
        os.write(master, command_text.encode() + b"\n")
        if not read_until(b"$ ", 180, start):
            raise RuntimeError(f"timeout or guest exit after {command_text}")
        chunk = bytes(output[start:])
        if re.search(rb"(?i)panic|kernel page fault|QTESTS: FAIL|GUEST_CASE .*FAIL",
                     chunk):
            raise RuntimeError(f"guest failure after {command_text}: {chunk[-2000:]!r}")
        if command_text.startswith("finaltests "):
            family = command_text.split(" ", 1)[1]
            require_guest_success(chunk, program="finaltests", family=family,
                                  required_cases=FAMILIES[family])
        elif command_text == "usertests":
            if b"usertests: all tests succeeded" not in chunk:
                raise RuntimeError(f"usertests failed: {chunk[-2000:]!r}")
        elif command_text == "mmaptest":
            if b"mmaptest: all tests succeeded" not in chunk:
                raise RuntimeError(f"mmaptest failed: {chunk[-2000:]!r}")
        output.extend(f"\nPRESSURE_COMMAND={command_text} RESULT=PASS\n".encode())
        save()
        return chunk

    try:
        if not read_until(b"$ ", 180):
            raise RuntimeError("guest did not reach shell")
        started = time.monotonic()
        rounds = 0
        commands = (
            "finaltests pressure", "finaltests pipe", "finaltests vm",
            "finaltests fs", "finaltests tools", "usertests", "mmaptest",
            "df", "ps", "iostat",
        )
        while time.monotonic() - started < args.seconds:
            for command_text in commands:
                run_guest(command_text)
                if time.monotonic() - started >= args.seconds:
                    break
            rounds += 1
            output.extend(f"PRESSURE_CHECKPOINT rounds={rounds} elapsed={int(time.monotonic() - started)}\n".encode())
            save()
        run_guest("usertests")
        run_guest("mmaptest")
        stats = run_guest("df")
        match = DF_STATS.search(stats)
        if match is None:
            raise RuntimeError(f"guest filesystem stats missing: {stats[-2000:]!r}")
        output.extend(b"PRESSURE_FINAL_FS_STATS=" + b" ".join(match.groups()) + b"\n")
        final_digest = hashlib.sha256()
        with image.open("rb") as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b""):
                final_digest.update(chunk)
        output.extend(f"IMAGE_SHA256_AFTER={final_digest.hexdigest()}\n".encode())
        output.extend(f"PRESSURE_ROUNDS={rounds}\nPRESSURE_SECONDS={int(time.monotonic() - started)}\n".encode())
        save()
    finally:
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGKILL)
        _, stderr = proc.communicate(timeout=10)
        os.close(master)
        if stderr:
            output.extend(b"\nQEMU_STDERR:\n" + stderr)
        save()
        image.unlink(missing_ok=True)
        if stderr and fatal_lines(stderr):
            raise RuntimeError("QEMU emitted fatal stderr during pressure run")


if __name__ == "__main__":
    main()
