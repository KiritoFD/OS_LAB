#!/usr/bin/env python3
"""Render captured terminal output as a crisp screenshot-style PNG."""
import argparse
import re
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ANSI = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")
def first_font(*paths):
    for path in paths:
        if Path(path).exists():
            return path
    raise SystemExit(f"no usable font found: {paths}")


FONT_PATH = first_font(
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "C:/Windows/Fonts/consola.ttf",
)
BOLD_PATH = first_font(
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
    "C:/Windows/Fonts/consolab.ttf",
    "C:/Windows/Fonts/msyhbd.ttc",
)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--title", default="")
    parser.add_argument("--tail", type=int, default=0)
    parser.add_argument("--head", type=int, default=0)
    parser.add_argument("--width", type=int, default=1500)
    args = parser.parse_args()

    text = args.input.read_text(encoding="utf-8", errors="replace")
    text = ANSI.sub("", text).replace("\r\n", "\n").replace("\r", "\n")
    text = "".join(c if c in "\n\t" or ord(c) >= 32
                   else f"^{chr(ord(c) + 64)}" for c in text)
    lines = text.splitlines()
    if args.tail > 0:
        lines = lines[-args.tail:]
    elif args.head > 0:
        lines = lines[:args.head]
    if not lines:
        raise SystemExit("input has no lines")

    font = ImageFont.truetype(FONT_PATH, 19)
    bold = ImageFont.truetype(BOLD_PATH, 22)
    padding = 28
    line_height = 29
    title_height = 58 if args.title else 0
    max_chars = max(len(line.expandtabs(4)) for line in lines)
    text_width = int(font.getlength("M") * max_chars)
    width = min(args.width, max(900, text_width + padding * 2))
    height = padding * 2 + title_height + line_height * len(lines)
    image = Image.new("RGB", (width, height), "#0c0f17")
    draw = ImageDraw.Draw(image)

    draw.rounded_rectangle((0, 0, width, height), radius=14, fill="#0c0f17",
                           outline="#2a3142", width=2)
    for i, color in enumerate(("#ff5f56", "#ffbd2e", "#27c93f")):
        x = padding + i * 24
        draw.ellipse((x, padding - 4, x + 13, padding + 9), fill=color)
    if args.title:
        draw.text((padding + 92, padding - 8), args.title, font=bold,
                  fill="#e6edf3")

    y = padding + title_height
    for line in lines:
        color = "#d7dee8"
        if "PASS" in line or "OK:" in line or "ALL OK" in line or "all tests succeeded" in line:
            color = "#7ee787"
        elif "FAIL" in line or "ERROR" in line or "(error)" in line:
            color = "#ff7b72"
        elif line.startswith("$") or line.startswith("(info)"):
            color = "#79c0ff"
        draw.text((padding, y), line.expandtabs(4), font=font, fill=color)
        y += line_height

    args.output.parent.mkdir(parents=True, exist_ok=True)
    image.save(args.output)
    print(args.output)


if __name__ == "__main__":
    main()
