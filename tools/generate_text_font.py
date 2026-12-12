#!/usr/bin/env python3
"""Generate a small uppercase text font as a BGR888 C header.

Output: src/text_font_bgr888.h
    static const unsigned char text_glyphs_bgr888[]
    Atlas of 27 glyphs (A-Z, space at index 26), each
    TEXT_GLYPH_WIDTH x TEXT_GLYPH_HEIGHT, BGR888, packed
    glyph-major (one contiguous block per glyph).
    Glyph background matches the button fill colour (55,58,64 RGB)
    so text tiles blend into buttons.
Re-run: /home/vivek/zephyrproject/.venv/bin/python tools/generate_text_font.py
"""
import os

from PIL import Image, ImageDraw, ImageFont

GLYPH_W, GLYPH_H = 18, 24
SCALE = 4
BG = (55, 58, 64)
FG = (245, 245, 245)
FONT_PATH = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZ "


def font(size):
    try:
        return ImageFont.truetype(FONT_PATH, int(size * SCALE))
    except OSError:
        return ImageFont.load_default()


def glyph_image(ch):
    img = Image.new("RGB", (GLYPH_W * SCALE, GLYPH_H * SCALE), BG)
    d = ImageDraw.Draw(img)
    d.text((GLYPH_W * SCALE // 2, GLYPH_H * SCALE // 2), ch, fill=FG,
           font=font(20), anchor="mm")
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

    if os.path.isdir("/tmp/opencode"):
        atlas = Image.new("RGB", (GLYPH_W * len(CHARS), GLYPH_H), BG)
        for i, glyph in enumerate(glyphs):
            atlas.paste(glyph, (i * GLYPH_W, 0))
        atlas.save("/tmp/opencode/text_font_preview.png")

    bgr = bytearray()
    for glyph in glyphs:
        bgr += to_bgr(glyph)
    assert len(bgr) == GLYPH_W * GLYPH_H * len(CHARS) * 3

    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_path = os.path.join(repo, "src", "text_font_bgr888.h")
    with open(out_path, "w") as f:
        f.write("/* Auto-generated text glyphs (BGR888) by "
                "tools/generate_text_font.py */\n")
        f.write("#pragma once\n\n")
        f.write(f"#define TEXT_GLYPH_WIDTH {GLYPH_W}\n")
        f.write(f"#define TEXT_GLYPH_HEIGHT {GLYPH_H}\n")
        f.write(f"#define TEXT_GLYPH_SPACE {len(CHARS) - 1}\n\n")
        f.write("static const unsigned char text_glyphs_bgr888[] = {\n")
        for i in range(0, len(bgr), 12):
            chunk = bgr[i:i + 12]
            f.write("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ", \n")
        f.write("};\n")

    print(f"wrote {out_path} ({len(bgr)} bytes, {len(CHARS)} glyphs)")


if __name__ == "__main__":
    main()
