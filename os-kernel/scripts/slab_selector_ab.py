#!/usr/bin/env python3
"""Run the selector comparison gate serially and save raw per-variant logs."""
import os
import pty
import select
import subprocess
import sys
import time
import tty
from pathlib import Path

if len(sys.argv) != 4:
    raise SystemExit("usage: slab_selector_ab.py BASELINE_BUILD CLZ_BUILD OUTPUT_DIR")

builds = {"loop": Path(sys.argv[1]), "clz": Path(sys.argv[2])}
out = Path(sys.argv[3])
out.mkdir(parents=True, exist_ok=True)
marker = b"slab_select_test: PASS"

for round_no in range(1, 6):
    order = ("loop", "clz") if round_no % 2 else ("clz", "loop")
    for variant in order:
        build = builds[variant]
        master, slave = pty.openpty()
        tty.setraw(master)
        command = [
            "qemu-system-aarch64", "-machine", "virt,gic-version=3",
            "-cpu", "cortex-a72", "-smp", "4", "-m", "4096",
            "-display", "none", "-monitor", "none", "-serial", "stdio",
            "-global", "virtio-mmio.force-legacy=false", "-kernel",
            str(build / "src/kernel8.elf"), "-drive",
            f"file={build / 'boot/sd.img'},if=none,format=raw,id=d0",
            "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
        ]
        proc = subprocess.Popen(command, stdin=slave, stdout=slave,
                                stderr=slave, close_fds=True)
        os.close(slave)
        output = bytearray()
        deadline = time.monotonic() + 25
        try:
            while marker not in output and time.monotonic() < deadline:
                ready, _, _ = select.select([master], [], [], 0.2)
                if ready:
                    try:
                        chunk = os.read(master, 65536)
                    except OSError:
                        break
                    if not chunk:
                        break
                    output.extend(chunk)
            if marker in output:
                time.sleep(0.2)
                while select.select([master], [], [], 0)[0]:
                    try:
                        chunk = os.read(master, 65536)
                    except OSError:
                        break
                    if not chunk:
                        break
                    output.extend(chunk)
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait(timeout=5)
            os.close(master)

        text = output.decode(errors="replace").replace("\r\n", "\n")
        path = out / f"round-{round_no}-{variant}.log"
        path.write_text(text, encoding="utf-8")
        if marker.decode() not in text or "slab_select_test: equivalent sizes=1..2048 PASS" not in text:
            raise SystemExit(f"gate failed or timed out: {path}")
        print(f"round={round_no} variant={variant}: PASS")
        for line in text.splitlines():
            if line.startswith("slab_selector_cycles workload="):
                print(line)
