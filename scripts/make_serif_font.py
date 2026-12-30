#!/usr/bin/env python3
"""Build proportional serif bitmaps for the PhotoPainter.

The panel only has solid colours, so each glyph is drawn several times
larger and then reduced. That keeps the serif shapes instead of the
chunky built-in 17-pixel font. Sizes are chosen at runtime from the
length of the passage.
"""

import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

# Default: Liberation Serif (SIL Open Font License), included in fonts/. Pass
# another TrueType/OpenType font file as the first argument to use it instead.
GEORGIA = (
    sys.argv[1]
    if len(sys.argv) > 1
    else str(Path(__file__).resolve().parents[1] / "fonts" / "LiberationSerif-Regular.ttf")
)
OUT_C = Path(__file__).resolve().parents[1] / "Pico_ePaper_73" / "lib" / "Fonts" / "font_serif.c"
OUT_H = Path(__file__).resolve().parents[1] / "Pico_ePaper_73" / "lib" / "Fonts" / "font_serif.h"
PREVIEW = Path(__file__).resolve().parents[1] / "sdcard" / "preview" / "serif.png"
SIZES = (22, 32, 42, 54)
SCALE = 4


def raster(px: int) -> tuple[list[int], list[bytes]]:
    face = ImageFont.truetype(GEORGIA, px * SCALE)
    ascent, descent = face.getmetrics()
    full_h = ascent + descent
    widths: list[int] = []
    bits: list[bytes] = []
    for code in range(32, 127):
        ch = chr(code)
        canvas = Image.new("L", (px * SCALE * 3, full_h), 0)
        draw = ImageDraw.Draw(canvas)
        draw.text((0, 0), ch, font=face, fill=255)
        bbox = canvas.getbbox()
        if ch == " " or bbox is None:
            widths.append(max(1, px // 3))
            bits.append(b"")
            continue
        crop = canvas.crop((bbox[0], 0, bbox[2], full_h))
        width = max(1, round(crop.width / SCALE))
        small = crop.resize((width, px), Image.Resampling.BOX)
        # Solid inside, empty outside; partial-coverage edge pixels become a
        # checkerboard, which reads as gray and smooths curves and serifs.
        cov = small.tobytes()
        raw = bytes(
            1 if p >= 170 else (1 if p >= 50 and (i % width + i // width) % 2 == 0 else 0)
            for i, p in enumerate(cov)
        )
        packed = bytearray()
        for y in range(px):
            row = raw[y * width : (y + 1) * width]
            byte = 0
            for x, bit in enumerate(row):
                if bit:
                    byte |= 0x80 >> (x % 8)
                if x % 8 == 7:
                    packed.append(byte)
                    byte = 0
            if width % 8:
                packed.append(byte)
        widths.append(width)
        bits.append(bytes(packed))
    return widths, bits


def c_array(name: str, data: bytes, per_line: int = 20) -> str:
    lines = []
    for i in range(0, len(data), per_line):
        chunk = ", ".join(f"0x{b:02x}" for b in data[i : i + per_line])
        lines.append(f"    {chunk},")
    body = "\n".join(lines) if lines else "    0"
    return f"static const uint8_t {name}[] = {{\n{body}\n}};\n"


def emit(size: int, widths: list[int], bits: list[bytes]) -> str:
    blob = bytearray()
    offsets = [0]
    for glyph in bits:
        blob += glyph
        offsets.append(len(blob))
    tag = f"serif{size}"
    parts = [
        c_array(f"{tag}_w", bytes(widths)),
        f"static const uint32_t {tag}_off[] = {{\n    "
        + ", ".join(str(n) for n in offsets)
        + "\n};\n",
        c_array(f"{tag}_bits", bytes(blob)),
        f"const SerifFont Serif{size} = {{ {size}, 95, {tag}_w, {tag}_off, {tag}_bits }};\n",
    ]
    return "\n".join(parts)


def preview(fonts: dict[int, tuple[list[int], list[bytes]]]) -> None:
    sample = "AT 7:16 P.M., LEAPMAN switched the light off."
    pad = 16
    height = pad + sum(px + pad for px in SIZES)
    image = Image.new("RGB", (2200, height), (255, 255, 255))
    y = pad
    for px in SIZES:
        widths, bits = fonts[px]
        x = pad
        for ch in sample:
            index = ord(ch) - 32
            w = widths[index]
            glyph = bits[index]
            if glyph:
                row_bytes = (w + 7) // 8
                for gy in range(px):
                    row = glyph[gy * row_bytes : (gy + 1) * row_bytes]
                    for gx in range(w):
                        if x + gx >= image.width or y + gy >= image.height:
                            continue
                        if row[gx // 8] & (0x80 >> (gx % 8)):
                            image.putpixel((x + gx, y + gy), (0, 0, 0))
            x += w + 1
        y += px + pad
    PREVIEW.parent.mkdir(parents=True, exist_ok=True)
    image.save(PREVIEW)


def main() -> None:
    fonts = {px: raster(px) for px in SIZES}
    header = """#ifndef FONT_SERIF_H_
#define FONT_SERIF_H_

#include <stdint.h>

typedef struct {
    int height;
    int count;
    const uint8_t *widths;
    const uint32_t *offsets;
    const uint8_t *bits;
} SerifFont;

extern const SerifFont Serif22;
extern const SerifFont Serif32;
extern const SerifFont Serif42;
extern const SerifFont Serif54;

#endif
"""
    body = ['#include "font_serif.h"', ""]
    body.extend(emit(px, *fonts[px]) for px in SIZES)
    OUT_H.write_text(header)
    OUT_C.write_text("\n".join(body))
    preview(fonts)
    print(f"wrote {OUT_C} ({OUT_C.stat().st_size} bytes)")
    print(f"wrote {PREVIEW}")


if __name__ == "__main__":
    main()
