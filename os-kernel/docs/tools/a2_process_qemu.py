#!/usr/bin/env python3
"""Run the independent process/Exec probe and repeated Lab2 gate in QEMU."""
import argparse
import os
import pty
import select
import subprocess
import time
import tty
from pathlib import Path

QEMU = os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64")


def qemu_command(build):
    return [
        QEMU,
        "-machine", "virt,gic-version=3",
        "-cpu", "cortex-a72",
        "-smp", "4",
        "-m", "4096",
        "-display", "none",
        "-monitor", "none",
        "-serial", "stdio",
        "-global", "virtio-mmio.force-legacy=false",
        "-drive", f"file={build / 'boot/sd.img'},if=none,format=raw,id=d0",
        "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
        "-kernel", str(build / "src/kernel8.elf"),
    ]


def run(build, output, marker, command=None, timeout=30):
    build = build.resolve()
    master, slave = pty.openpty()
    tty.setraw(master)
    proc = subprocess.Popen(qemu_command(build), cwd=build, stdin=slave,
                            stdout=slave, stderr=subprocess.PIPE,
                            close_fds=True)
    os.close(slave)
    data = bytearray()
    start = 0
    deadline = time.monotonic() + timeout
    sent = command is None
    try:
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                break
            ready, _, _ = select.select([master], [], [], 0.1)
            if ready:
                try:
                    chunk = os.read(master, 8192)
                except OSError:
                    break
                if not chunk:
                    break
                data.extend(chunk)

            if command is not None and not sent and b"$ " in data:
                start = len(data)
                os.write(master, command)
                sent = True
            if sent and marker in data[start:]:
                break
        output.write_bytes(data)
        result = bytes(data[start:])
        if not sent or marker not in result:
            raise RuntimeError(f"{output.name}: marker missing or timed out")
        if b"PANIC" in result or b"FAIL:" in result:
            raise RuntimeError(f"{output.name}: guest panic/failure")
        return result
    finally:
        if proc.poll() is None:
            proc.kill()
        try:
            _, stderr = proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            _, stderr = proc.communicate()
        output.with_suffix(".stderr.log").write_bytes(stderr)
        os.close(master)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--proc-build", type=Path, required=True)
    parser.add_argument("--lab2-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--lab2-runs", type=int, default=20)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    process = run(args.proc_build, args.output / "proctest-qemu.log",
                  b"proctest: all tests succeeded", b"proctest\n", 180)
    for marker in (b"execprobe PASS", b"execstateprobe PASS"):
        if marker not in process:
            raise RuntimeError(f"proctest missing {marker.decode()}")

    results = []
    for run_no in range(1, args.lab2_runs + 1):
        serial = run(args.lab2_build,
                     args.output / f"lab2-run-{run_no:02d}.log",
                     b"proc_test PASS", timeout=20)
        results.append(serial)
        print(f"Lab2 {run_no}/{args.lab2_runs}: PASS", flush=True)

    (args.output / "lab2-summary.log").write_text(
        f"Lab2 gate PASS {len(results)}/{args.lab2_runs}\n", encoding="utf-8")
    print("Process/Exec QEMU probe: PASS", flush=True)


if __name__ == "__main__":
    main()
