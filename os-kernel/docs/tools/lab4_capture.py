#!/usr/bin/env python3
"""Capture real Lab4 QEMU serial output from a local tmux terminal."""
import os
import subprocess
import time
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build"
OUT = ROOT / "docs" / "assets"
OUT.mkdir(parents=True, exist_ok=True)
SESSION = "os-lab4-capture"


def tmux(*args, check=True):
    return subprocess.run(["tmux", *args], check=check, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


def pane_text(history=True):
    args = ["capture-pane", "-p", "-t", SESSION]
    if history:
        args += ["-S", "-5000"]
    return tmux(*args)


def wait_for(text, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        data = pane_text()
        if text in data:
            return data
        time.sleep(0.1)
    raise RuntimeError("timeout waiting for %r\n%s" % (text, data[-3000:]))


def screenshot(name, text):
    text = text.rstrip()
    path = OUT / name
    (OUT / (path.stem + ".txt")).write_text(text + "\n", encoding="utf-8")
    lines = text.splitlines()
    if len(lines) > 48:
        lines = lines[-48:]
    font_path = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
    font = ImageFont.truetype(font_path, 18)
    cw = 11
    ch = 24
    width = max(len(line) for line in lines) * cw + 32
    image = Image.new("RGB", (width, len(lines) * ch + 24), "#10141b")
    draw = ImageDraw.Draw(image)
    for row, line in enumerate(lines):
        draw.text((16, 8 + row * ch), line, font=font, fill="#e6edf3")
    image.save(path)
    print(path)


subprocess.run(["tmux", "kill-session", "-t", SESSION], check=False,
               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
tmux("new-session", "-d", "-s", SESSION, "-x", "160", "-y", "50",
     "cd %s && exec qemu-system-aarch64 -machine virt,gic-version=3 "
     "-cpu cortex-a72 -smp 4 -m 4096 -display none -monitor none "
     "-serial stdio -global virtio-mmio.force-legacy=false "
     "-drive file=boot/sd.img,if=none,format=raw,id=d0 "
     "-device virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0 "
     "-kernel src/kernel8.elf" % BUILD)
tmux("set-option", "-t", SESSION, "history-limit", "5000")
try:
    boot = wait_for("\n$", 90)
    screenshot("lab4-io.png", boot)
finally:
    subprocess.run(["tmux", "kill-session", "-t", SESSION], check=False)
