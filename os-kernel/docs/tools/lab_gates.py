#!/usr/bin/env python3
"""Build and capture the official Lab1/2/3 early-boot gates in QEMU."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
import pty
import select
import subprocess
import time
import tty
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = Path(os.environ.get("OS_BUILD", ROOT / "build"))
LOGS = Path(os.environ.get("OS_LOG_DIR", ROOT / "docs" / "logs"))
MARKERS = {
    1: [b"kalloc_test PASS"],
    2: [b"proc_test PASS"],
    3: [b"vm_test PASS", b"user_proc_test PASS"],
}


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_gate(gate, run, timeout, evidence_prefix):
    image = BUILD / "boot" / "sd.img"
    image_hash_before = sha256(image)
    started_utc = datetime.now(timezone.utc).isoformat()
    started = time.monotonic()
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
    marker_times = {}
    last_serial_time = None
    serial_eof = False
    deadline = started + timeout
    stop_reason = "deadline"
    qemu_exit_before_cleanup = None
    serial_error = None
    try:
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                qemu_exit_before_cleanup = proc.returncode
                stop_reason = "qemu-exited"
                break
            ready, _, _ = select.select([master], [], [], 0.2)
            if ready:
                try:
                    chunk = os.read(master, 65536)
                except OSError as exc:
                    serial_error = str(exc)
                    stop_reason = "serial-read-error"
                    break
                if not chunk:
                    serial_eof = True
                    stop_reason = "serial-eof"
                    break
                data.extend(chunk)
                elapsed = time.monotonic() - started
                last_serial_time = elapsed
                for marker in MARKERS[gate]:
                    if marker not in marker_times and marker in data:
                        marker_times[marker.decode()] = elapsed
            if all(marker in data for marker in MARKERS[gate]):
                # Let the final runtime statistics drain before stopping QEMU.
                time.sleep(0.5)
                while select.select([master], [], [], 0)[0]:
                    try:
                        chunk = os.read(master, 65536)
                    except OSError:
                        break
                    if not chunk:
                        serial_eof = True
                        break
                    data.extend(chunk)
                    last_serial_time = time.monotonic() - started
                stop_reason = "markers-complete"
                break
    finally:
        qemu_exit_before_cleanup = proc.poll()
        qemu_was_alive_at_stop = qemu_exit_before_cleanup is None
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=10)
        qemu_exit_after_cleanup = proc.returncode
        os.close(master)
    elapsed = time.monotonic() - started
    text = data.decode(errors="replace").replace("\r\n", "\n").replace("\r", "\n")
    path = LOGS / f"lab{gate}-gate-run{run}.log"
    path.write_text(text, encoding="utf-8")
    raw_path = LOGS / f"lab{gate}-gate-run{run}.raw.bin"
    raw_path.write_bytes(data)
    metadata = {
        "gate": gate,
        "run": run,
        "started_utc": started_utc,
        "elapsed_seconds": elapsed,
        "deadline_seconds": timeout,
        "stop_reason": stop_reason,
        "qemu_was_alive_at_stop": qemu_was_alive_at_stop,
        "qemu_exit_before_cleanup": qemu_exit_before_cleanup,
        "qemu_exit_after_cleanup": qemu_exit_after_cleanup,
        "serial_error": serial_error,
        "serial_eof": serial_eof,
        "command": cmd,
        "cpu_count": 4,
        "image": str(image),
        "image_sha256_before": image_hash_before,
        "image_sha256_after": sha256(image),
        "raw_serial_path": str(raw_path),
        "raw_serial_bytes": len(data),
        "last_serial_seconds_since_start": last_serial_time,
        "serial_silent_seconds_at_stop": (
            elapsed - last_serial_time if last_serial_time is not None else elapsed
        ),
        "marker_first_observed_seconds": marker_times,
        "markers_required": [marker.decode() for marker in MARKERS[gate]],
        "markers_missing": [marker.decode() for marker in MARKERS[gate]
                            if marker not in data],
    }
    meta_path = LOGS / f"lab{gate}-gate-run{run}.meta.json"
    meta_path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    if evidence_prefix:
        prefix = Path(evidence_prefix)
        prefix.parent.mkdir(parents=True, exist_ok=True)
        prefix.with_suffix(".log").write_text(text, encoding="utf-8")
        prefix.with_suffix(".raw.bin").write_bytes(data)
        prefix.with_suffix(".meta.json").write_text(
            json.dumps(metadata, indent=2) + "\n", encoding="utf-8"
        )
    missing = [m.decode() for m in MARKERS[gate] if m not in data]
    bad = "PANIC" in text or "FAIL:" in text
    if missing or bad:
        raise SystemExit(
            f"{path}: stop={stop_reason}, elapsed={elapsed:.2f}s, "
            f"qemu_alive_at_stop={qemu_was_alive_at_stop}, "
            f"missing={missing}, panic_or_fail={bad}, meta={meta_path}"
        )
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
    parser.add_argument("--timeout", type=float, default=300)
    parser.add_argument("--evidence-prefix")
    args = parser.parse_args()
    LOGS.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cmake", "-S", str(ROOT), "-B", str(BUILD),
                    f"-DOS_LAB_GATE={args.gate}"], check=True)
    subprocess.run(["cmake", "--build", str(BUILD), "--target", "kernel8.elf",
                    "-j4"], check=True)
    for run in range(1, args.runs + 1):
        run_gate(args.gate, run, args.timeout, args.evidence_prefix)


if __name__ == "__main__":
    main()
