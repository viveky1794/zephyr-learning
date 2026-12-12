#!/usr/bin/env python3
"""Generate a small digital-number font as a BGR888 C header.

Output: src/digital_font_bgr888.h
    static const unsigned char digital_glyphs_bgr888[]
    Atlas of 11 glyphs (0-9, colon at index 10), each
    DIGITAL_GLYPH_WIDTH x DIGITAL_GLYPH_HEIGHT, BGR888.
    Glyph background matches the watch-face band colour (24,24,28 RGB)
    so tiles blend into the dark band below the dial.
Re-run: /home/vivek/zephyrproject/.venv/bin/python tools/generate_digital_font.py
"""
import os

from PIL import Image, ImageDraw, ImageFont

GLYPH_W, GLYPH_H = 36, 54
SCALE = 4
BG = (24, 24, 28)
FG = (255, 176, 32)  # amber
FONT_PATH = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
CHARS = "0123456789:"


def font(size):
    try:
        return ImageFont.truetype(FONT_PATH, int(size * SCALE))
    except OSError:
        return ImageFont.load_default()


def glyph_image(ch):
    img = Image.new("RGB", (GLYPH_W * SCALE, GLYPH_H * SCALE), BG)
    d = ImageDraw.Draw(img)
    d.text((GLYPH_W * SCALE // 2, GLYPH_H * SCALE // 2), ch, fill=FG,
           font=font(52), anchor="mm")
    return img.resize((GLYPH_W, GLYPH_H), Image.LANCZOS)


def to_bgr(img):
    rgb = img.tobytes()
    bgr = bytearray(len(rgb))
    bgr[0::3] = rgb[2::3]
    bgr[1::3] = rgb[1::3]
    bgr[2::3] = rgb[0::3]
    return bgr


def main():
    glyphs = [glyph_image(ch) for ch in CHARS]

    # Preview strip (for visual checking only).
    atlas = Image.new("RGB", (GLYPH_W * len(CHARS), GLYPH_H), BG)
    for i, glyph in enumerate(glyphs):
        atlas.paste(glyph, (i * GLYPH_W, 0))
    if os.path.isdir("/tmp/opencode"):
        atlas.save("/tmp/opencode/digital_font_preview.png")

    # Pack the header glyph-major: each glyph is one contiguous
    # GLYPH_W x GLYPH_H BGR888 block, so the C code can point
    # directly into glyph i at offset i * GLYPH_W * GLYPH_H * 3.
    # (Packing the wide preview atlas row-major instead would
    # scramble every glyph on the display.)
    bgr = bytearray()
    for glyph in glyphs:
        bgr += to_bgr(glyph)
    assert len(bgr) == GLYPH_W * GLYPH_H * len(CHARS) * 3

    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_path = os.path.join(repo, "src", "digital_font_bgr888.h")
    with open(out_path, "w") as f:
        f.write("/* Auto-generated digital glyphs (BGR888) by "
                "tools/generate_digital_font.py */\n")
        f.write("#pragma once\n\n")
        f.write(f"#define DIGITAL_GLYPH_WIDTH {GLYPH_W}\n")
        f.write(f"#define DIGITAL_GLYPH_HEIGHT {GLYPH_H}\n")
        f.write(f"#define DIGITAL_GLYPH_COLON {len(CHARS) - 1}\n\n")
        f.write("static const unsigned char digital_glyphs_bgr888[] = {\n")
        for i in range(0, len(bgr), 12):
            chunk = bgr[i:i + 12]
            f.write("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ", \n")
        f.write("};\n")

    print(f"wrote {out_path} ({len(bgr)} bytes, {len(CHARS)} glyphs)")


if __name__ == "__main__":
    main()
