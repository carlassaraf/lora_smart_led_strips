#!/usr/bin/env python3
"""
md2pdf.py - Render a Markdown document to an A4 PDF next to it.

    pip install -r docs/tools/requirements.txt
    python3 docs/tools/md2pdf.py docs/MQTT_GUIDE.md [more.md ...]

Markdown -> HTML with Python-Markdown (tables, fenced code, syntax
highlighting), HTML -> PDF with headless Google Chrome. The page header
(file name, date) and footer (page n / total) are CSS @page margin boxes.

Chrome is looked up in the usual macOS/Linux locations; set CHROME to
override.
"""
import argparse
import datetime as dt
import html
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import markdown

CHROME_CANDIDATES = [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Applications/Chromium.app/Contents/MacOS/Chromium",
    "google-chrome",
    "google-chrome-stable",
    "chromium",
    "chromium-browser",
]

CSS = """
@page {
  size: A4;
  margin: 18mm 16mm 16mm 16mm;
  @top-left     { content: "%(name)s"; font: 8pt -apple-system, "Helvetica Neue", Arial, sans-serif; color: #666; }
  @top-right    { content: "%(date)s"; font: 8pt -apple-system, "Helvetica Neue", Arial, sans-serif; color: #666; }
  @bottom-center { content: counter(page) " / " counter(pages); font: 8pt -apple-system, "Helvetica Neue", Arial, sans-serif; color: #666; }
}
body { font: 10pt/1.55 -apple-system, "Helvetica Neue", Arial, sans-serif; color: #222; }
h1 { font-size: 21pt; font-weight: 400; border-bottom: 1px solid #ddd; padding-bottom: .2em; margin: 0 0 .6em; }
h2 { font-size: 15pt; font-weight: 400; margin: 1.3em 0 .5em; break-after: avoid; }
h3 { font-size: 12pt; font-weight: 400; margin: 1.1em 0 .4em; break-after: avoid; }
p, li { orphans: 3; widows: 3; }
code { font: 8.6pt/1.4 Menlo, Consolas, monospace; color: #c7710c; }
pre { background: #f6f6f6; border: 1px solid #e4e4e4; border-radius: 3px; padding: .7em 1em;
      white-space: pre-wrap; word-break: break-all; break-inside: avoid; }
pre code { color: #333; }
table { border-collapse: collapse; width: 100%%; margin: .6em 0 1em; font-size: 9pt; }
th { text-align: left; border-bottom: 2px solid #ccc; padding: .35em .5em; }
td { border-bottom: 1px solid #e4e4e4; padding: .35em .5em; vertical-align: top; }
tr { break-inside: avoid; }
blockquote { margin: .8em 0; padding: .4em 1em; border-left: 4px solid #6aa6d8; background: #f4f8fb; color: #444; }
a { color: #2a6ebb; text-decoration: none; }
%(pygments)s
"""


def find_chrome() -> str:
    env = os.environ.get("CHROME")
    if env:
        return env
    for c in CHROME_CANDIDATES:
        path = c if os.path.isabs(c) else shutil.which(c)
        if path and os.path.exists(path):
            return path
    sys.exit("md2pdf: Google Chrome/Chromium not found (set CHROME=/path/to/chrome)")


def render(md_path: Path, chrome: str) -> Path:
    from pygments.formatters import HtmlFormatter

    body = markdown.markdown(
        md_path.read_text(encoding="utf-8"),
        extensions=["tables", "fenced_code", "codehilite", "sane_lists"],
        extension_configs={"codehilite": {"guess_lang": False}},
    )
    css = CSS % {
        "name": md_path.name,
        "date": dt.date.today().isoformat(),
        "pygments": HtmlFormatter(style="default").get_style_defs(".codehilite"),
    }
    doc = (f"<!DOCTYPE html><html><head><meta charset='utf-8'>"
           f"<title>{html.escape(md_path.name)}</title><style>{css}</style></head>"
           f"<body>{body}</body></html>")
    pdf_path = md_path.with_suffix(".pdf")
    with tempfile.TemporaryDirectory() as tmp:
        html_path = Path(tmp) / "doc.html"
        html_path.write_text(doc, encoding="utf-8")
        subprocess.run(
            [chrome, "--headless", "--disable-gpu", "--no-pdf-header-footer",
             f"--print-to-pdf={pdf_path}", html_path.as_uri()],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
    return pdf_path


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0].strip())
    ap.add_argument("files", nargs="+", type=Path, help="Markdown files; each PDF is written next to its source")
    args = ap.parse_args()
    chrome = find_chrome()
    for f in args.files:
        print(render(f.resolve(), chrome))


if __name__ == "__main__":
    main()
