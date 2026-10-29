#!/usr/bin/env python3
"""Generate packaging/mr.ico: a rounded dark tile with an isometric cube.

Deterministic by construction -- no timestamps, no randomness, no external
image. Every size is rasterised here with 4x4 supersampling, so re-running the
script must reproduce the committed bytes (the M4-04 gate compares them).

The icon is stored as uncompressed 32-bit BGRA DIBs rather than embedded PNGs:
every Windows version since 2000 reads that form, and it keeps this file free of
a second encoder. Sizes 16/32/48/64/128/256 match what Explorer and the taskbar
actually request.

Usage: python tools/generate_icon.py [output.ico]
"""

import struct
import sys
from pathlib import Path

SIZES = (16, 32, 48, 64, 128, 256)

BG_TOP = (30, 42, 56)
BG_BOTTOM = (16, 23, 31)
FACE_TOP = (242, 180, 92)
FACE_LEFT = (207, 133, 61)
FACE_RIGHT = (163, 98, 44)

TILE_MARGIN = 0.06
TILE_RADIUS = 0.18

CUBE_W = 0.30
CUBE_H = 0.1732
CUBE_D = 0.22
CUBE_CX = 0.5
CUBE_CY = 0.5

TOP_FACE = (
    (CUBE_CX, CUBE_CY - CUBE_D / 2 - CUBE_H),
    (CUBE_CX + CUBE_W, CUBE_CY - CUBE_D / 2),
    (CUBE_CX, CUBE_CY - CUBE_D / 2 + CUBE_H),
    (CUBE_CX - CUBE_W, CUBE_CY - CUBE_D / 2),
)
LEFT_FACE_POLY = (
    (CUBE_CX - CUBE_W, CUBE_CY - CUBE_D / 2),
    (CUBE_CX, CUBE_CY - CUBE_D / 2 + CUBE_H),
    (CUBE_CX, CUBE_CY + CUBE_D / 2 + CUBE_H),
    (CUBE_CX - CUBE_W, CUBE_CY + CUBE_D / 2),
)
RIGHT_FACE_POLY = (
    (CUBE_CX, CUBE_CY - CUBE_D / 2 + CUBE_H),
    (CUBE_CX + CUBE_W, CUBE_CY - CUBE_D / 2),
    (CUBE_CX + CUBE_W, CUBE_CY + CUBE_D / 2),
    (CUBE_CX, CUBE_CY + CUBE_D / 2 + CUBE_H),
)

SAMPLES = 4


def poly_bbox(poly):
    xs = [p[0] for p in poly]
    ys = [p[1] for p in poly]
    return min(xs), min(ys), max(xs), max(ys)


TOP_BBOX = poly_bbox(TOP_FACE)
LEFT_BBOX = poly_bbox(LEFT_FACE_POLY)
RIGHT_BBOX = poly_bbox(RIGHT_FACE_POLY)


def inside_poly(poly, bbox, x, y):
    if x < bbox[0] or y < bbox[1] or x > bbox[2] or y > bbox[3]:
        return False
    inside = False
    j = len(poly) - 1
    for i in range(len(poly)):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > y) != (yj > y):
            if x < (xj - xi) * (y - yi) / (yj - yi) + xi:
                inside = not inside
        j = i
    return inside


def inside_tile(x, y):
    if x < TILE_MARGIN or y < TILE_MARGIN or x > 1 - TILE_MARGIN or y > 1 - TILE_MARGIN:
        return False
    lo = TILE_MARGIN + TILE_RADIUS
    hi = 1 - TILE_MARGIN - TILE_RADIUS
    cx = lo if x < lo else hi if x > hi else x
    cy = lo if y < lo else hi if y > hi else y
    dx = x - cx
    dy = y - cy
    return dx * dx + dy * dy <= TILE_RADIUS * TILE_RADIUS


def lerp(a, b, t):
    return a + (b - a) * t


def render_rgba(size):
    step = 1.0 / (size * SAMPLES)
    total = SAMPLES * SAMPLES
    pixels = bytearray(size * size * 4)
    for py in range(size):
        for px in range(size):
            r = g = b = 0.0
            covered = 0
            for sy in range(SAMPLES):
                for sx in range(SAMPLES):
                    x = (px * SAMPLES + sx) * step + step / 2
                    y = (py * SAMPLES + sy) * step + step / 2
                    if not inside_tile(x, y):
                        continue
                    covered += 1
                    t = y
                    cr = lerp(BG_TOP[0], BG_BOTTOM[0], t)
                    cg = lerp(BG_TOP[1], BG_BOTTOM[1], t)
                    cb = lerp(BG_TOP[2], BG_BOTTOM[2], t)
                    if inside_poly(TOP_FACE, TOP_BBOX, x, y):
                        cr, cg, cb = FACE_TOP
                    elif inside_poly(LEFT_FACE_POLY, LEFT_BBOX, x, y):
                        cr, cg, cb = FACE_LEFT
                    elif inside_poly(RIGHT_FACE_POLY, RIGHT_BBOX, x, y):
                        cr, cg, cb = FACE_RIGHT
                    r += cr
                    g += cg
                    b += cb
            o = (py * size + px) * 4
            if covered:
                pixels[o + 0] = int(round(b / covered))
                pixels[o + 1] = int(round(g / covered))
                pixels[o + 2] = int(round(r / covered))
                pixels[o + 3] = int(round(255 * covered / total))
    return pixels


def dib_bytes(size):
    rgba = render_rgba(size)
    header = struct.pack(
        "<IiiHHIIiiII",
        40,          # biSize
        size,        # biWidth
        size * 2,    # biHeight: XOR bitmap followed by the AND mask
        1,           # biPlanes
        32,          # biBitCount
        0,           # biCompression: BI_RGB
        size * size * 4,
        0, 0, 0, 0,
    )
    xor = bytearray(size * size * 4)
    for y in range(size):
        src = (size - 1 - y) * size * 4
        dst = y * size * 4
        xor[dst:dst + size * 4] = rgba[src:src + size * 4]
    stride = ((size + 31) // 32) * 4
    and_mask = bytes(stride * size)
    return header + bytes(xor) + and_mask


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "packaging/mr.ico")
    images = [dib_bytes(size) for size in SIZES]
    count = len(images)
    offset = 6 + 16 * count
    entries = bytearray()
    for size, data in zip(SIZES, images):
        entries += struct.pack(
            "<BBBBHHII",
            0 if size >= 256 else size,
            0 if size >= 256 else size,
            0, 0, 1, 32, len(data), offset,
        )
        offset += len(data)
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, "wb") as f:
        f.write(struct.pack("<HHH", 0, 1, count))
        f.write(entries)
        for data in images:
            f.write(data)
    print(f"icon: {out} | {count} images ({'/'.join(str(s) for s in SIZES)}) | {out.stat().st_size} bytes")


if __name__ == "__main__":
    main()
