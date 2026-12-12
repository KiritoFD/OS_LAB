#!/usr/bin/env python3
"""Render a repository Markdown report to a self-contained, paginated PDF."""
import argparse
import html
from pathlib import Path

import markdown
from weasyprint import HTML

CSS = r"""
@font-face {
  font-family: "ReportCJK";
  src: url("file:///mnt/c/Windows/Fonts/NotoSansSC-VF.ttf");
}
@page {
  size: A4;
  margin: 20mm 18mm 20mm 18mm;
  @bottom-center {
    content: counter(page);
    font-family: "Noto Sans CJK SC", "Microsoft YaHei", sans-serif;
    font-size: 9pt;
    color: #666;
  }
}
html { font-family: "ReportCJK", "Noto Sans CJK SC", "Microsoft YaHei", sans-serif; }
body { font-size: 10.5pt; line-height: 1.65; color: #202124; }
h1 { font-size: 20pt; line-height: 1.35; margin: 0 0 0.7em; }
h2 { font-size: 15pt; margin: 1.25em 0 0.55em; border-bottom: 1px solid #bbb; padding-bottom: 0.2em; }
h3 { font-size: 12pt; margin: 1em 0 0.4em; }
h2, h3 { break-after: avoid; }
p { margin: 0.45em 0; text-align: justify; }
ul, ol { margin: 0.4em 0 0.7em 1.5em; padding: 0; }
li { margin: 0.2em 0; }
code { font-family: "DejaVu Sans Mono", "Noto Sans Mono CJK SC", monospace; font-size: 0.88em; background: #f3f4f6; padding: 0.08em 0.25em; border-radius: 3px; }
pre { background: #f5f6f8; border: 1px solid #ddd; border-radius: 4px; padding: 9px 11px; white-space: pre-wrap; overflow-wrap: anywhere; line-height: 1.4; }
pre code { background: transparent; padding: 0; font-size: 8.5pt; }
table { border-collapse: collapse; width: 100%; margin: 0.7em 0; font-size: 9.5pt; }
th, td { border: 1px solid #bbb; padding: 5px 7px; vertical-align: top; }
th { background: #eef1f5; }
img { max-width: 100%; height: auto; display: block; margin: 0.7em auto; break-inside: avoid; }
blockquote { border-left: 3px solid #aaa; margin: 0.7em 0; padding: 0.1em 1em; color: #555; }
a { color: #174ea6; text-decoration: none; }
hr { border: 0; border-top: 1px solid #ccc; }
"""


def convert(source: Path, destination: Path) -> None:
    text = source.read_text(encoding="utf-8")
    body = markdown.markdown(
        text,
        extensions=["tables", "fenced_code", "sane_lists", "toc"],
        output_format="html5",
    )
    document = (
        "<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        f"<title>{html.escape(source.stem)}</title><style>{CSS}</style></head>"
        f"<body>{body}</body></html>"
    )
    destination.parent.mkdir(parents=True, exist_ok=True)
    HTML(string=document, base_url=str(source.parent.resolve())).write_pdf(destination)
    print(destination)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path, nargs="?")
    args = parser.parse_args()
    destination = args.destination or args.source.with_suffix(".pdf")
    convert(args.source, destination)


if __name__ == "__main__":
    main()
