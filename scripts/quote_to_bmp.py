#!/usr/bin/env python3
"""Render one literature-clock quote as a PhotoPainter BMP.

The stock firmware (GUI_ReadBmp_RGB_7Color) only accepts 24-bit BMP at
480x800 or 800x480, and it only maps these exact colours:

    black  (0, 0, 0)
    white  (255, 255, 255)
    green  (0, 255, 0)
    blue   (0, 0, 255)
    red    (255, 0, 0)
    yellow (255, 255, 0)
    orange (255, 128, 0)

Any other RGB value is left unset on the panel. This script draws with
normal fonts, then snaps every pixel to the nearest of those seven.
"""

from __future__ import annotations

import argparse
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

W, H = 480, 800  # portrait; the frame is taller than it is wide

# Exact colours the Pico firmware matches (RGB, as Pillow stores them).
BLACK = (0, 0, 0)
WHITE = (255, 255, 255)
RED = (255, 0, 0)

GEORGIA = "/System/Library/Fonts/Supplemental/Georgia.ttf"
GEORGIA_BOLD = "/System/Library/Fonts/Supplemental/Georgia Bold.ttf"
GEORGIA_ITALIC = "/System/Library/Fonts/Supplemental/Georgia Italic.ttf"

# 7:16 p.m. from quotes/litclock_annotated.csv (False Impression, sfw).
QUOTE = (
    "AT 7:16 P.M., LEAPMAN switched the light off in his office "
    "and stepped into the corridor. He closed his door but didn’t lock it. "
    "He walked toward the bank of elevators, aware that the only office "
    "light still shining was coming from under the chairman’s door."
)
TIME_PHRASE = "7:16 P.M."
TITLE = "False Impression"
AUTHOR = "Jeffrey Archer"
CLOCK = "7:16"


def font(path: str, size: int) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype(path, size)


def wrap_words(draw: ImageDraw.ImageDraw, text: str, face: ImageFont.FreeTypeFont, width: int) -> list[str]:
    lines: list[str] = []
    current = ""
    for word in text.split():
        trial = word if not current else f"{current} {word}"
        if draw.textlength(trial, font=face) <= width:
            current = trial
        else:
            if current:
                lines.append(current)
            current = word
    if current:
        lines.append(current)
    return lines


def draw_mixed_line(
    draw: ImageDraw.ImageDraw,
    xy: tuple[int, int],
    line: str,
    face: ImageFont.FreeTypeFont,
    phrase: str,
    ink: tuple[int, int, int],
    accent: tuple[int, int, int],
) -> None:
    """Draw one wrapped line, colouring the time phrase when it falls here."""
    x, y = xy
    # Split so the accent can sit in the middle of a line.
    if phrase and phrase in line:
        before, _, after = line.partition(phrase)
        parts = ((before, ink), (phrase, accent), (after, ink))
    else:
        parts = ((line, ink),)
    for text, colour in parts:
        if not text:
            continue
        draw.text((x, y), text, font=face, fill=colour)
        x += int(draw.textlength(text, font=face))


def render(scale: int = 3) -> Image.Image:
    sw, sh = W * scale, H * scale
    image = Image.new("RGB", (sw, sh), WHITE)
    draw = ImageDraw.Draw(image)

    clock_face = font(GEORGIA, 92 * scale)
    kicker = font(GEORGIA, 16 * scale)
    title_face = font(GEORGIA_ITALIC, 22 * scale)
    author_face = font(GEORGIA, 20 * scale)

    margin = 40 * scale
    text_width = sw - margin * 2

    label = "LITERATURE CLOCK"
    label_w = draw.textlength(label, font=kicker)
    draw.text(((sw - label_w) / 2, 48 * scale), label, font=kicker, fill=BLACK)

    clock_w = draw.textlength(CLOCK, font=clock_face)
    clock_y = 88 * scale
    draw.text(((sw - clock_w) / 2, clock_y), CLOCK, font=clock_face, fill=RED)

    rule_y = clock_y + 108 * scale
    draw.rectangle((margin, rule_y, sw - margin, rule_y + 2 * scale), fill=BLACK)

    quote_top = rule_y + 40 * scale
    # Title, a gap, author, and a bottom margin.
    attr_h = 78 * scale
    quote_bottom = sh - 48 * scale - attr_h

    body_px = 34
    while body_px >= 22:
        body = font(GEORGIA, body_px * scale)
        lines = wrap_words(draw, QUOTE, body, text_width)
        line_h = int(body.size * 1.38)
        block_h = line_h * len(lines)
        if block_h <= quote_bottom - quote_top:
            break
        body_px -= 2
    else:
        body = font(GEORGIA, 22 * scale)
        lines = wrap_words(draw, QUOTE, body, text_width)
        line_h = int(body.size * 1.38)
        block_h = line_h * len(lines)

    y = quote_top + max(0, (quote_bottom - quote_top - block_h) // 2)
    for line in lines:
        line_w = draw.textlength(line, font=body)
        x = (sw - line_w) / 2
        draw_mixed_line(draw, (int(x), int(y)), line, body, TIME_PHRASE, BLACK, RED)
        y += line_h

    title_w = draw.textlength(TITLE, font=title_face)
    author_w = draw.textlength(AUTHOR, font=author_face)
    attr_top = max(y + 28 * scale, sh - 48 * scale - attr_h)
    draw.text(((sw - title_w) / 2, attr_top), TITLE, font=title_face, fill=BLACK)
    draw.text(((sw - author_w) / 2, attr_top + 36 * scale), AUTHOR, font=author_face, fill=BLACK)

    # Antialiased red lands nearer orange than red. This page only uses
    # black, white, and red, so snap to those three.
    small = image.resize((W, H), Image.Resampling.BOX)
    pixels = small.load()
    for py in range(H):
        for px in range(W):
            pixels[px, py] = snap_ink(pixels[px, py])
    return small


def snap_ink(rgb: tuple[int, int, int]) -> tuple[int, int, int]:
    r, g, b = rgb
    if r > g + 40 and r > b + 40 and r > 90:
        return RED
    if (r + g + b) / 3 < 170:
        return BLACK
    return WHITE


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "sdcard" / "pic" / "1916.bmp",
    )
    args = parser.parse_args()
    image = render()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    image.save(args.output, format="BMP")
    # Keep the preview out of pic/. The firmware lists every file there
    # and will stall on anything that is not a 24-bit BMP.
    preview = args.output.parent.parent / "preview" / (args.output.stem + ".png")
    preview.parent.mkdir(parents=True, exist_ok=True)
    image.save(preview, format="PNG")
    print(f"wrote {args.output} ({args.output.stat().st_size} bytes)")
    print(f"wrote {preview}")


if __name__ == "__main__":
    main()
