#!/usr/bin/env python3
"""Generate a 320x480 analog watch face as a BGR888 C header.

Output: src/watch_face_320x480_bgr888.h
    static const unsigned char watch_face_bgr888[]
    (320 * 480 * 3 bytes, byte order B, G, R per pixel)

The face is drawn at 4x and downscaled for smooth edges.
Center (160,240), face radius 150.
Re-run: /home/vivek/zephyrproject/.venv/bin/python tools/generate_watch_face.py
"""
import math
import os

from PIL import Image, ImageDraw, ImageFont

WIDTH, HEIGHT = 320, 480
CENTER_X, CENTER_Y = WIDTH // 2, HEIGHT // 2
FACE_RADIUS = 150
SCALE = 4  # supersampling factor for anti-aliased edges

FONT_PATH = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"


def font(size):
    try:
        return ImageFont.truetype(FONT_PATH, int(size * SCALE))
    except OSError:
        return ImageFont.load_default()


def s(value):
    """Scale a coordinate/size to supersampled resolution."""
    return value * SCALE


def point(cx, cy, radius, angle_deg):
    a = math.radians(angle_deg)
    return (s(cx + radius * math.sin(a)), s(cy - radius * math.cos(a)))


def main():
    img = Image.new("RGB", (WIDTH * SCALE, HEIGHT * SCALE), (24, 24, 28))
    d = ImageDraw.Draw(img)
    cx, cy = CENTER_X, CENTER_Y

    # Rim (outer dark ring) + dial face
    r = FACE_RADIUS
    d.ellipse([s(cx - r), s(cy - r), s(cx + r), s(cy + r)], fill=(35, 35, 35))
    r_in = r - 8
    d.ellipse([s(cx - r_in), s(cy - r_in), s(cx + r_in), s(cy + r_in)],
              fill=(242, 240, 233))

    # Minute track circle just inside the hour ticks
    r_track = 140
    d.ellipse([s(cx - r_track), s(cy - r_track), s(cx + r_track), s(cy + r_track)],
              outline=(180, 178, 168), width=s(1))

    # Tick marks: 60 total, longer/thicker every 5 (hours)
    for i in range(60):
        angle = i * 6
        if i % 5 == 0:
            r_outer, r_inner, w = 138, 118, 5
        else:
            r_outer, r_inner, w = 138, 128, 2
        d.line([point(cx, cy, r_inner, angle), point(cx, cy, r_outer, angle)],
               fill=(20, 20, 20), width=s(w))

    # Numerals 1..12
    f_num = font(27)
    for hour in range(1, 13):
        x, y = point(cx, cy, 97, hour * 30)
        d.text((x, y), str(hour), fill=(20, 20, 20), font=f_num, anchor="mm")

    # Brand text above center
    d.text((s(cx), s(cy - 52)), "ZEPHYR", fill=(90, 88, 80),
           font=font(15), anchor="mm")

    # Center hub (hands will be drawn over this in later stages)
    hr = 8
    d.ellipse([s(cx - hr), s(cy - hr), s(cx + hr), s(cy + hr)], fill=(20, 20, 20))

    img = img.resize((WIDTH, HEIGHT), Image.LANCZOS)

    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    preview = "/tmp/opencode/watch_face_preview.png"
    if os.path.isdir("/tmp/opencode"):
        img.save(preview)

    # Convert RGB -> BGR byte order (matches panel setup: B,G,R per pixel)
    rgb = img.tobytes()
    bgr = bytearray(len(rgb))
    bgr[0::3] = rgb[2::3]
    bgr[1::3] = rgb[1::3]
    bgr[2::3] = rgb[0::3]
    assert len(bgr) == WIDTH * HEIGHT * 3

    out_path = os.path.join(repo, "src", "watch_face_320x480_bgr888.h")
    with open(out_path, "w") as f:
        f.write("/* Auto-generated 320x480 watch face (BGR888) "
                "by tools/generate_watch_face.py */\n")
        f.write("#pragma once\n\n")
        f.write(f"#define WATCH_FACE_WIDTH {WIDTH}\n")
        f.write(f"#define WATCH_FACE_HEIGHT {HEIGHT}\n")
        f.write("#define WATCH_FACE_BPP 3\n\n")
        f.write("static const unsigned char watch_face_bgr888[] = {\n")
        for i in range(0, len(bgr), 12):
            chunk = bgr[i:i + 12]
            f.write("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ", \n")
        f.write("};\n")

    print(f"wrote {out_path} ({len(bgr)} bytes)")
    print(f"preview: {preview}")


if __name__ == "__main__":
    main()
