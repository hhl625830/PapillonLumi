#!/usr/bin/env python3
"""Render the color palette double-ring bitmap for the Papillon Nest color page.

Generates main/assets/color_palette.c (LVGL ARGB8888 image, 360x360) and
scripts/color_palette_preview.png for visual inspection.

Bands (radius from center 180,180):
  58..132   hue conic gradient (0 deg = 12 o'clock, clockwise)
  132..143  white gap ring
  143..180  brightness conic gradient
  else      transparent

Usage: python3 scripts/gen_color_palette.py   (run from papillon_nest/)
"""

import math
import os
import struct
import zlib

SIZE = 360
CX = CY = SIZE / 2.0

# Conic gradient stops: (angle_deg, (r, g, b)). Linear RGB interpolation.
HUE_STOPS = [
    (0.0, (0xFF, 0x5D, 0x6C)),    # coral
    (72.0, (0xFF, 0xCC, 0x00)),   # yellow
    (144.0, (0x50, 0xFF, 0x50)),  # green
    (216.0, (0x00, 0xFF, 0xFF)),  # cyan
    (288.0, (0x5D, 0x6C, 0xFF)),  # blue-violet
    (360.0, (0xFF, 0x5D, 0x6C)),  # back to coral
]
BRIGHT_STOPS = [
    (0.0, (0xFF, 0xFF, 0xFF)),
    (180.0, (0x7F, 0x7F, 0x7F)),
    (240.0, (0x00, 0x00, 0x00)),
    (300.0, (0x7F, 0x7F, 0x7F)),
    (360.0, (0xFF, 0xFF, 0xFF)),
]

OUT_C = os.path.join(os.path.dirname(__file__), "..", "main", "assets", "color_palette.c")
OUT_PREVIEW = os.path.join(os.path.dirname(__file__), "color_palette_preview.png")


def conic_color(stops, angle):
    for (a1, c1), (a2, c2) in zip(stops, stops[1:]):
        if a1 <= angle <= a2:
            t = (angle - a1) / (a2 - a1) if a2 > a1 else 0.0
            return tuple(round(c1[i] + (c2[i] - c1[i]) * t) for i in range(3))
    return stops[-1][1]


def sample_at(x, y):
    """Return (r, g, b) or None for a subsample point."""
    dx = x - CX
    dy = y - CY
    r = math.hypot(dx, dy)
    if r < 58.0 or r > 180.0:
        return None
    angle = (math.degrees(math.atan2(dy, dx)) + 90.0) % 360.0
    if r <= 132.0:
        return conic_color(HUE_STOPS, angle)
    if r < 143.0:
        return (0xFF, 0xFF, 0xFF)
    return conic_color(BRIGHT_STOPS, angle)


def render():
    ss = 4  # 4x4 supersampling per pixel
    pixels = bytearray()
    for y in range(SIZE):
        for x in range(SIZE):
            rs = gs = bs = hits = 0
            for j in range(ss):
                for i in range(ss):
                    color = sample_at(x + (i + 0.5) / ss, y + (j + 0.5) / ss)
                    if color is None:
                        continue
                    rs += color[0]
                    gs += color[1]
                    bs += color[2]
                    hits += 1
            total = ss * ss
            alpha = round(hits * 255 / total)
            if hits:
                r, g, b = round(rs / hits), round(gs / hits), round(bs / hits)
            else:
                r = g = b = 0
            pixels.extend((b, g, r, alpha))  # LVGL ARGB8888 memory order: B,G,R,A
    return bytes(pixels)


def write_c_file(pixels):
    lines = []
    lines.append("#if defined(LV_LVGL_H_INCLUDE_SIMPLE)")
    lines.append('#include "lvgl.h"')
    lines.append("#elif defined(LV_BUILD_TEST)")
    lines.append('#include "../lvgl.h"')
    lines.append("#else")
    lines.append('#include "lvgl/lvgl.h"')
    lines.append("#endif")
    lines.append("")
    lines.append("")
    lines.append("#ifndef LV_ATTRIBUTE_MEM_ALIGN")
    lines.append("#define LV_ATTRIBUTE_MEM_ALIGN")
    lines.append("#endif")
    lines.append("")
    lines.append("#ifndef LV_ATTRIBUTE_LARGE_CONST")
    lines.append("#define LV_ATTRIBUTE_LARGE_CONST")
    lines.append("#endif")
    lines.append("")
    lines.append("static const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST")
    lines.append("uint8_t color_palette_map[] = {")
    for i in range(0, len(pixels), 16):
        chunk = pixels[i : i + 16]
        lines.append("    " + ",".join("0x%02x" % v for v in chunk) + ",")
    lines.append("};")
    lines.append("")
    lines.append("const lv_image_dsc_t color_palette = {")
    lines.append("  .header.magic = LV_IMAGE_HEADER_MAGIC,")
    lines.append("  .header.cf = LV_COLOR_FORMAT_ARGB8888,")
    lines.append("  .header.flags = 0,")
    lines.append("  .header.w = %d," % SIZE)
    lines.append("  .header.h = %d," % SIZE)
    lines.append("  .header.stride = %d," % (SIZE * 4))
    lines.append("  .data_size = sizeof(color_palette_map),")
    lines.append("  .data = color_palette_map,")
    lines.append("};")
    lines.append("")
    with open(OUT_C, "w") as f:
        f.write("\n".join(lines))
    print("wrote %s (%d bytes map)" % (OUT_C, len(pixels)))


def write_preview_png(pixels):
    """Composite onto the device page background for a browser eyeball check."""

    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    bg = (0x0B, 0x0F, 0x16)
    raw = bytearray()
    for y in range(SIZE):
        raw.append(0)
        for x in range(SIZE):
            i = (y * SIZE + x) * 4
            b, g, r, a = pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]
            t = a / 255.0
            raw.extend(
                (
                    round(r * t + bg[0] * (1 - t)),
                    round(g * t + bg[1] * (1 - t)),
                    round(b * t + bg[2] * (1 - t)),
                )
            )
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    png += chunk(b"IEND", b"")
    with open(OUT_PREVIEW, "wb") as f:
        f.write(png)
    print("wrote %s" % OUT_PREVIEW)


def main():
    pixels = render()
    write_c_file(pixels)
    write_preview_png(pixels)


if __name__ == "__main__":
    main()
