#!/usr/bin/env python3
"""Build and capture the official Lab1/2/3 early-boot gates in QEMU."""
import argparse
import os
import pty
import select
import subprocess
import time
import tty
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build"
LOGS = ROOT / "docs" / "logs"
MARKERS = {
    1: [b"kalloc_test PASS"],
    2: [b"proc_test PASS"],
    3: [b"vm_test PASS", b"user_proc_test PASS"],
}


def run_gate(gate, run):
    master, slave = pty.openpty()
    tty.setraw(master)
    cmd = [
        "qemu-system-aarch64", "-machine", "virt,gic-version=3",
        "-cpu", "cortex-a72", "-smp", "4", "-m", "4096",
        "-display", "none", "-monitor", "none", "-serial", "stdio",
        "-global", "virtio-mmio.force-legacy=false",
        "-drive", "file=boot/sd.img,if=none,format=raw,id=d0",
        "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
        "-kernel", "src/kernel8.elf",
    ]
    proc = subprocess.Popen(cmd, cwd=BUILD, stdin=slave, stdout=slave,
                            stderr=subprocess.STDOUT, close_fds=True)
    os.close(slave)
    data = bytearray()
    deadline = time.monotonic() + 300
    try:
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                break
            ready, _, _ = select.select([master], [], [], 0.2)
            if ready:
                try:
                    chunk = os.read(master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                data.extend(chunk)
            if all(marker in data for marker in MARKERS[gate]):
                # Let the final runtime statistics drain before stopping QEMU.
                time.sleep(0.5)
                while select.select([master], [], [], 0)[0]:
                    try:
                        chunk = os.read(master, 65536)
                    except OSError:
                        break
                    if not chunk:
                        break
                    data.extend(chunk)
                break
    finally:
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=10)
        os.close(master)
    text = data.decode(errors="replace").replace("\r\n", "\n").replace("\r", "\n")
    path = LOGS / f"lab{gate}-gate-run{run}.log"
    path.write_text(text, encoding="utf-8")
    missing = [m.decode() for m in MARKERS[gate] if m not in data]
    bad = "PANIC" in text or "FAIL:" in text
    if missing or bad:
        raise SystemExit(f"{path}: missing={missing}, panic_or_fail={bad}")
    print(f"{path.name}: PASS")
    if gate == 1:
        for line in text.splitlines():
            if line.startswith(("Total:", "Usage:")):
                print(line)
    elif gate == 3:
        start = text.find("Runtime:")
        print(text[start:start + 1200])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--gate", type=int, choices=(1, 2, 3), required=True)
    parser.add_argument("--runs", type=int, default=1)
    args = parser.parse_args()
    LOGS.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cmake", "-S", str(ROOT), "-B", str(BUILD),
                    f"-DOS_LAB_GATE={args.gate}"], check=True)
    subprocess.run(["cmake", "--build", str(BUILD), "--target", "kernel8.elf",
                    "-j4"], check=True)
    for run in range(1, args.runs + 1):
        run_gate(args.gate, run)


if __name__ == "__main__":
    main()
