#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
"""scripts/make_readme_example.py - builds the comparison picture of the README
(docs/images/example.png): every photo as the original and as the HAM6 result,
converted with the default settings of the command-line tool.

Left column: the canvas the encoder saw (--canvas-png: the photo scaled to the
screen size), right column: the decoded HAM6 result (--preview). Both are
enlarged with hard pixel edges, so that single pixels stay visible.

Usage:
  scripts/make_readme_example.py [--renderham build/tools/renderham/renderHAM]
                                 [--zoom 2] -o docs/images/example.png PHOTO [PHOTO ...]

Example (the picture in the README):
  scripts/make_readme_example.py -o docs/images/example.png \\
      examples/amiga_scene.jpg examples/sunflower.jpg

Needs Pillow. Run it from the project root after building (scripts/build.sh).
"""
import argparse
import os
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

MARGIN = 16        # around and between the pictures
LABEL_HEIGHT = 30  # band with the column titles above the first row
BACKGROUND = (255, 255, 255)
TEXT = (30, 30, 30)


def load_font(size):
    for name in ("DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                 "/Library/Fonts/Arial.ttf", "C:/Windows/Fonts/arial.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def convert(renderham, photo, workdir, index):
    """Converts one photo with default settings; returns (canvas image, HAM6 image)."""
    iff = os.path.join(workdir, f"{index}.iff")
    preview = os.path.join(workdir, f"{index}_preview.png")
    canvas = os.path.join(workdir, f"{index}_canvas.png")
    subprocess.run([renderham, "-i", photo, "-o", iff, "--preview", preview, "--canvas-png", canvas],
                   check=True, stdout=subprocess.DEVNULL)
    return Image.open(canvas).convert("RGB"), Image.open(preview).convert("RGB")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("photos", nargs="+", help="source photos, one row each")
    parser.add_argument("-o", "--output", required=True, help="PNG file to write")
    parser.add_argument("--renderham", default="build/tools/renderham/renderHAM",
                        help="the command-line tool (default: build/tools/renderham/renderHAM)")
    parser.add_argument("--zoom", type=int, default=2, help="pixel enlargement (default 2)")
    args = parser.parse_args()

    if not os.access(args.renderham, os.X_OK):
        sys.exit(f"error: {args.renderham} not found; build first (scripts/build.sh) or pass --renderham")

    rows = []
    with tempfile.TemporaryDirectory() as work:
        for i, photo in enumerate(args.photos):
            rows.append(convert(args.renderham, photo, work, i))

    w, h = rows[0][1].size
    for canvas, result in rows:
        if canvas.size != (w, h) or result.size != (w, h):
            sys.exit("error: all conversions must have the same screen size")
    cw, ch = w * args.zoom, h * args.zoom

    width = MARGIN + 2 * cw + MARGIN + MARGIN
    height = LABEL_HEIGHT + len(rows) * ch + (len(rows) - 1) * MARGIN + MARGIN
    sheet = Image.new("RGB", (width, height), BACKGROUND)
    draw = ImageDraw.Draw(sheet)
    font = load_font(15)
    x_left, x_right = MARGIN, MARGIN + cw + MARGIN
    draw.text((x_left, 6), f"Original (scaled to {w}x{h})", fill=TEXT, font=font)
    draw.text((x_right, 6), f"HAM6 result, {w}x{h}, 4096 colors from a 16-color palette", fill=TEXT, font=font)
    for r, (canvas, result) in enumerate(rows):
        y = LABEL_HEIGHT + r * (ch + MARGIN)
        sheet.paste(canvas.resize((cw, ch), Image.NEAREST), (x_left, y))
        sheet.paste(result.resize((cw, ch), Image.NEAREST), (x_right, y))

    sheet.save(args.output, optimize=True)
    print(f"written: {args.output} ({width}x{height})")


if __name__ == "__main__":
    main()
