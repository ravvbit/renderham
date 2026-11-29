#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 rawbit (@ravvbit). AI-generated with Claude (Anthropic) under human direction; see README.md.
"""scripts/make_readme_example.py - builds the comparison pictures of the README
(docs/images/example*.png): every photo as the original and as one or more HAM6
results, converted with the command-line tool.

The original column is the canvas the encoder saw (--canvas-png: the photo scaled
to the screen size), a result column is the decoded HAM6 picture (--preview).
Everything is enlarged with hard pixel edges, so that single pixels stay visible.
Without --variant there is one result column made with the default settings.

Usage:
  scripts/make_readme_example.py [options] -o OUT.png PHOTO [PHOTO ...]

Options:
  --renderham PATH        the command-line tool (default build/tools/renderham/renderHAM)
  --zoom N                pixel enlargement (default 2)
  --per-row N             photos side by side in one row of the sheet (default 1)
  --variant "LABEL|OPTS"  one more result column, converted with the options OPTS
                          (repeat for several columns), e.g. "best|--profile best".
                          The options must not change the canvas (no --crop, --fit, ...).
  --original-label TEXT   title of the original column
  --no-original           leave the original column out
  --maps                  add two columns made with the first result's settings: the map of
                          the HAM operations per pixel (black = Select, red/green/blue =
                          Modify R/G/B) and the error map (white = large error)

The pictures of the README (docs/images/) are made with these commands, from the project root:
  P="examples/amiga_scene.jpg examples/sunflower.jpg examples/colorful.jpg examples/graveyard_lambo.jpg"
  scripts/make_readme_example.py --zoom 1 --per-row 2 --original-label "Original (scaled to 320x256)" \\
      --variant "HAM6 result (default settings)|" -o docs/images/example.png $P
  scripts/make_readme_example.py --zoom 1 --original-label Original --variant "none|--dither none" \\
      --variant "floyd-steinberg (default)|--dither floyd-steinberg" --variant "bayer|--dither bayer" \\
      -o docs/images/example-dithering.png examples/sunflower.jpg examples/graveyard_lambo.jpg
  scripts/make_readme_example.py --zoom 1 --maps --original-label Original --variant "HAM6 result|" \\
      -o docs/images/example-maps.png examples/graveyard_lambo.jpg

Needs Pillow. Run it from the project root after building (scripts/build.sh).
"""
import argparse
import os
import shlex
import subprocess
import sys
import tempfile

from PIL import Image, ImageChops, ImageDraw, ImageFont

MARGIN = 16        # around and between the pictures
GROUP_GAP = 24     # between two photos in the same row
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


def convert(renderham, photo, options, workdir, tag, maps=False):
    """Converts one photo; returns (canvas image, HAM6 image, [map images])."""
    iff = os.path.join(workdir, f"{tag}.iff")
    preview = os.path.join(workdir, f"{tag}_preview.png")
    canvas = os.path.join(workdir, f"{tag}_canvas.png")
    command = [renderham, "-i", photo, "-o", iff, "--preview", preview, "--canvas-png", canvas]
    map_paths = []
    if maps:
        map_paths = [os.path.join(workdir, f"{tag}_ham_map.png"), os.path.join(workdir, f"{tag}_error_map.png")]
        command += ["--ham-map", map_paths[0], "--error-map", map_paths[1]]
    subprocess.run(command + options, check=True, stdout=subprocess.DEVNULL)
    return (Image.open(canvas).convert("RGB"), Image.open(preview).convert("RGB"),
            [Image.open(m).convert("RGB") for m in map_paths])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("photos", nargs="+", help="source photos")
    parser.add_argument("-o", "--output", required=True, help="PNG file to write")
    parser.add_argument("--renderham", default="build/tools/renderham/renderHAM")
    parser.add_argument("--zoom", type=int, default=2)
    parser.add_argument("--per-row", type=int, default=1)
    parser.add_argument("--variant", action="append", default=[], metavar="LABEL|OPTS")
    parser.add_argument("--original-label", default=None)
    parser.add_argument("--no-original", action="store_true")
    parser.add_argument("--maps", action="store_true")
    args = parser.parse_args()

    if not os.access(args.renderham, os.X_OK):
        sys.exit(f"error: {args.renderham} not found; build first (scripts/build.sh) or pass --renderham")
    if args.zoom < 1 or args.per_row < 1:
        sys.exit("error: --zoom and --per-row must be at least 1")

    variants = []  # (label or None for the default title, options)
    for v in args.variant:
        label, _, opts = v.partition("|")
        variants.append((label.strip(), shlex.split(opts)))
    if not variants:
        variants = [(None, [])]

    # photo -> (canvas, [results])
    photos = []
    with tempfile.TemporaryDirectory() as work:
        for i, photo in enumerate(args.photos):
            canvas, results, extra = None, [], []
            for j, (_, opts) in enumerate(variants):
                c, r, m = convert(args.renderham, photo, opts, work, f"{i}_{j}", maps=args.maps and j == 0)
                extra += m
                if canvas is None:
                    canvas = c
                elif ImageChops.difference(c, canvas).getbbox() is not None:
                    sys.exit(f"error: the options of variant {j + 1} change the canvas of {photo}; "
                             "use only options of the encoder (profile, dither, quantizer, ...)")
                results.append(r)
            photos.append((canvas, results, extra))

    w, h = photos[0][0].size
    for canvas, results, extra in photos:
        if canvas.size != (w, h) or any(r.size != (w, h) for r in results + extra):
            sys.exit("error: all conversions must have the same screen size")
    cw, ch = w * args.zoom, h * args.zoom

    titles = []
    if not args.no_original:
        titles.append(args.original_label or f"Original (scaled to {w}x{h})")
    for label, _ in variants:
        titles.append(label or f"HAM6 result, {w}x{h}, 4096 colors from a 16-color palette")
    if args.maps:
        titles += ["HAM operations", "Error map"]
    ncols = len(titles)
    group_w = ncols * cw + (ncols - 1) * MARGIN

    per_row = min(args.per_row, len(photos))
    nrows = -(-len(photos) // per_row)
    width = MARGIN + per_row * group_w + (per_row - 1) * GROUP_GAP + MARGIN
    height = LABEL_HEIGHT + nrows * ch + (nrows - 1) * MARGIN + MARGIN
    sheet = Image.new("RGB", (width, height), BACKGROUND)
    draw = ImageDraw.Draw(sheet)
    font = load_font(15)

    for index, (canvas, results, extra) in enumerate(photos):
        row, col = divmod(index, per_row)
        x0 = MARGIN + col * (group_w + GROUP_GAP)
        y = LABEL_HEIGHT + row * (ch + MARGIN)
        tiles = ([] if args.no_original else [canvas]) + results + extra
        for k, tile in enumerate(tiles):
            x = x0 + k * (cw + MARGIN)
            sheet.paste(tile.resize((cw, ch), Image.NEAREST), (x, y))
            if row == 0:
                draw.text((x, 6), titles[k], fill=TEXT, font=font)

    sheet.save(args.output, optimize=True)
    print(f"written: {args.output} ({width}x{height}, {os.path.getsize(args.output) // 1024} KB)")


if __name__ == "__main__":
    main()
