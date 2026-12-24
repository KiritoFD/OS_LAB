#!/usr/bin/env python3
"""Run deterministic WAL crash cuts against independent raw images."""
import argparse
import hashlib
import json
import os
import pty
import re
import select
import shutil
import signal
import subprocess
import sys
import time
import tty
from pathlib import Path


CUT_MARKER = re.compile(rb"G06_CRASH_CUT ordinal=(\d+) block=(\d+)")


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


class Guest:
    def __init__(self, qemu, build, image, cpus):
        master, slave = pty.openpty()
        tty.setraw(master)
        self.master = master
        self.proc = subprocess.Popen(
            [qemu, "-machine", "virt,gic-version=3", "-cpu", "cortex-a72",
             "-smp", str(cpus), "-m", "4096", "-display", "none",
             "-monitor", "none", "-serial", "stdio",
             "-global", "virtio-mmio.force-legacy=false", "-drive",
             f"file={image},if=none,format=raw,id=d0", "-device",
             "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0", "-kernel",
             "src/kernel8.elf"],
            cwd=build,
            stdin=slave,
            stdout=slave,
            stderr=subprocess.PIPE,
            close_fds=True,
            start_new_session=True,
        )
        os.close(slave)
        self.output = bytearray()

    def pump(self, seconds, marker=None, offset=0):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if marker is not None and marker in self.output[offset:]:
                return True
            if self.proc.poll() is not None:
                self.drain(0.1)
                return marker is None or marker in self.output[offset:]
            ready, _, _ = select.select([self.master], [], [], 0.1)
            if ready:
                data = os.read(self.master, 65536)
                if not data:
                    return marker is None or marker in self.output
                self.output.extend(data)
        return marker is None or marker in self.output[offset:]

    def drain(self, seconds):
        self.pump(seconds)

    def send(self, command, marker=b"$ ", timeout=90):
        start = len(self.output)
        os.write(self.master, command)
        if not self.pump(timeout, marker, start):
            raise RuntimeError(f"timeout after {command!r}")
        return bytes(self.output[start:])

    def kill(self):
        if self.proc.poll() is None:
            os.killpg(self.proc.pid, signal.SIGKILL)
        stderr = self.proc.communicate(timeout=10)[1]
        os.close(self.master)
        return stderr


def launch(qemu, build, image, cpus):
    guest = Guest(qemu, build, image, cpus)
    if not guest.pump(180, b"$ "):
        stderr = guest.kill()
        raise RuntimeError("guest did not reach shell: " +
                           stderr.decode(errors="replace"))
    return guest


def check_safe(data):
    text = data.decode(errors="replace")
    if re.search(r"\b(?:PANIC|ASSERT(?:ION)?|PROC CORRUPTION)\b", text,
                 re.IGNORECASE):
        raise RuntimeError("fatal guest output before/after cut")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--cuts", type=int, default=12)
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--qemu", default=os.environ.get(
        "QEMU_SYSTEM_AARCH64", "qemu-system-aarch64"))
    args = parser.parse_args()
    if args.cuts < 1:
        raise SystemExit("--cuts must be positive")
    image = args.build / "boot" / "sd.img"
    kernel = args.build / "src" / "kernel8.elf"
    if not image.is_file() or not kernel.is_file():
        raise SystemExit("build image/kernel is missing")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    results = []
    for cut in range(1, args.cuts + 1):
        cut_image = args.output_dir / f"cut-{cut:02d}.img"
        shutil.copyfile(image, cut_image)
        transcript = bytearray()
        record = {"cut": cut, "image_sha256_before": sha256(cut_image)}
        guest = launch(args.qemu, args.build, cut_image, args.cpus)
        try:
            start = len(guest.output)
            os.write(guest.master, f"crashtest crash-cut {cut}\n".encode())
            if not guest.pump(120, b"G06_CRASH_CUT ordinal=", start):
                transcript = bytes(guest.output[start:])
                (args.output_dir / f"cut-{cut:02d}-command.log").write_bytes(
                    transcript
                )
                if b"G06_CRASH_CUT_NOT_REACHED" in transcript:
                    record["reached"] = False
                    record["output"] = transcript.decode(errors="replace")
                    guest.kill()
                    results.append(record)
                    cut_image.unlink()
                    break
                raise RuntimeError(
                    "crash-cut command did not reach a cut marker: " +
                    transcript.decode(errors="replace")[-4000:]
                )
            guest.drain(0.5)
            transcript.extend(guest.output[start:])
            match = CUT_MARKER.search(transcript)
            if match is None:
                record["reached"] = False
                record["output"] = transcript.decode(errors="replace")
                guest.kill()
                cut_image.unlink()
                results.append(record)
                break
            record["reached"] = True
            record["ordinal"] = int(match.group(1))
            record["block"] = int(match.group(2))
            guest.kill()
            subprocess.run(["sync", "-f", str(cut_image)], check=True)
        except Exception:
            guest.kill()
            raise

        recovery = launch(args.qemu, args.build, cut_image, args.cpus)
        try:
            out = recovery.send(b"crashtest crash-recover\n", b"G06_POST_RECOVERY: OK", 120)
            out += recovery.send(b"echo $?\n", b"$ ", 30)
            check_safe(out)
            record["recovery"] = out.decode(errors="replace")
        finally:
            recovery.kill()

        post = launch(args.qemu, args.build, cut_image, args.cpus)
        try:
            out = post.send(b"crashtest crash-postcheck\n", b"G06_POSTCHECK: OK", 90)
            out += post.send(b"echo $?\n", b"$ ", 30)
            check_safe(out)
            record["postcheck"] = out.decode(errors="replace")
        finally:
            post.kill()
        record["image_sha256_after"] = sha256(cut_image)
        (args.output_dir / f"cut-{cut:02d}.log").write_text(
            json.dumps(record, indent=2) + "\n", encoding="utf-8")
        results.append(record)
        cut_image.unlink()

    (args.output_dir / "summary.json").write_text(
        json.dumps({"cuts": results, "cpus": args.cpus}, indent=2) + "\n",
        encoding="utf-8",
    )
    reached = [record for record in results if record.get("reached")]
    print(f"G06_CRASH_CUTS: PASS reached={len(reached)}")


if __name__ == "__main__":
    main()
