#!/usr/bin/env python3
"""Convert photos to 24-bit BMPs for the PhotoPainter 7-color panel.

Each input produces <name>_land.bmp (800x480) and <name>_port.bmp (480x800)
unless --land or --port is given. Pixels are dithered onto the seven panel
colors, using the exact RGB values the stock BMP reader recognises.

  python3 scripts/convert_image.py images/*.jpg --out sdcard/pic
  python3 scripts/convert_image.py photo.jpg --fit      # letterbox, no crop
  python3 scripts/convert_image.py photo.jpg --no-dither
  python3 scripts/convert_image.py photo.jpg --focus 0.75,0.5   # crop around the right

Author: Markus van Kempen <Markus.van.Kempen@gmail.com>
"""
import argparse
import os
import re
import sys

from PIL import Image, ImageOps

# black, white, green, blue, red, yellow, orange (panel order)
PALETTE = [
    (0, 0, 0), (255, 255, 255), (0, 255, 0), (0, 0, 255),
    (255, 0, 0), (255, 255, 0), (255, 128, 0),
]


# What the glass really looks like. Dithering against these gives far better
# photos than dithering against pure primaries.
PERCEIVED = [
    (25, 30, 33), (232, 232, 232), (18, 95, 32), (33, 64, 126),
    (160, 24, 32), (232, 200, 0), (180, 80, 30),
]


def palette_image():
    flat = [c for rgb in PERCEIVED for c in rgb]
    flat += [0] * (768 - len(flat))
    pal = Image.new("P", (1, 1))
    pal.putpalette(flat)
    return pal


def convert(src, size, fit, dither, focus=(0.5, 0.5)):
    img = ImageOps.exif_transpose(Image.open(src)).convert("RGB")
    if fit:
        img = ImageOps.contain(img, size, Image.Resampling.LANCZOS)
        canvas = Image.new("RGB", size, (255, 255, 255))
        canvas.paste(img, ((size[0] - img.width) // 2, (size[1] - img.height) // 2))
        img = canvas
    else:
        img = ImageOps.fit(img, size, Image.Resampling.LANCZOS, centering=focus)
    mode = Image.Dither.FLOYDSTEINBERG if dither else Image.Dither.NONE
    idx = img.quantize(palette=palette_image(), dither=mode)
    flat = [c for rgb in PALETTE for c in rgb]
    flat += [0] * (768 - len(flat))
    idx.putpalette(flat)
    return idx.convert("RGB")


def safe_name(path):
    base = os.path.splitext(os.path.basename(path))[0].lower()
    return re.sub(r"[^a-z0-9]+", "", base) or "image"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inputs", nargs="+")
    ap.add_argument("--out", default=".", help="output folder")
    ap.add_argument("--land", action="store_true", help="only 800x480")
    ap.add_argument("--port", action="store_true", help="only 480x800")
    ap.add_argument("--fit", action="store_true", help="letterbox instead of cropping")
    ap.add_argument("--no-dither", action="store_true")
    ap.add_argument("--focus", default="0.5,0.5",
                    help="where the crop is centered, X,Y from 0 to 1 (0,0 is top left). "
                         "Use it when the subject is off to one side.")
    a = ap.parse_args()
    fx, _, fy = a.focus.partition(",")
    focus = (min(max(float(fx), 0.0), 1.0), min(max(float(fy or 0.5), 0.0), 1.0))

    os.makedirs(a.out, exist_ok=True)
    variants = []
    if a.land or not a.port:
        variants.append(("land", (800, 480)))
    if a.port or not a.land:
        variants.append(("port", (480, 800)))

    for src in a.inputs:
        for tag, size in variants:
            out = os.path.join(a.out, f"{safe_name(src)}_{tag}.bmp")
            convert(src, size, a.fit, not a.no_dither, focus).save(out, "BMP")
            print(f"{src} -> {out} ({size[0]}x{size[1]}, {os.path.getsize(out) // 1024} KB)")


if __name__ == "__main__":
    sys.exit(main())
