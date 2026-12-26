#!/usr/bin/env python3
"""Generate the M23 particle atlas fixtures (self-authored, deterministic).

Five 4x4 atlases of 32x32 RGBA cells (128x128 RGBA8 PNG) are drawn from
closed-form math, so every run writes byte-identical files and no third-party
asset is involved. The renderer binds one atlas per emitter and picks the cell
from the particle's spawn serial, giving each particle a distinct silhouette.

Outputs:
  assets/particles/smoke.png
  assets/particles/fire.png
  assets/particles/dust.png
  assets/particles/rain.png
  assets/particles/snow.png
"""

from __future__ import annotations

import math
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "assets" / "particles"
CELL = 32
GRID = 4
SIZE = CELL * GRID

STYLES = ("smoke", "fire", "dust", "rain", "snow")


def cell_pixel(style: str, cell: int, u: float, v: float) -> tuple[int, int, int, int]:
    """Return RGBA8 for one texel of one atlas cell; u,v are in [-1, 1]."""
    variant = cell * 0.37
    if style == "rain":
        # A thin vertical streak with softened ends.
        along = 1.0 - min(1.0, abs(v))
        across = max(0.0, 1.0 - abs(u) * (7.0 + variant))
        alpha = (along ** 0.55) * (across ** 1.4)
        return (196, 214, 238, int(round(255 * alpha)))
    if style == "snow":
        r2 = u * u + v * v
        alpha = max(0.0, 1.0 - r2) ** 2
        twinkle = 0.85 + 0.15 * math.sin(cell * 1.7 + u * 3.0 + v * 2.0)
        return (240, 245, 255, int(round(255 * alpha * twinkle)))

    # Soft radial puffs for smoke / fire / dust. Each cell shifts the centre and
    # adds a small low-frequency wobble so the atlas shows visible variation.
    cx = 0.09 * math.sin(variant * 2.1)
    cy = 0.09 * math.cos(variant * 1.7)
    dx = u - cx
    dy = v - cy
    angle = math.atan2(dy, dx)
    radius = math.hypot(dx, dy)
    wobble = 0.10 * math.sin(angle * (3 + cell % 3) + variant) + \
        0.05 * math.cos(angle * 5 - variant)
    edge = 0.88 + wobble
    alpha = max(0.0, 1.0 - radius / edge) ** 1.6
    if style == "smoke":
        shade = 0.62 + 0.22 * math.cos(radius * 3.0 + variant)
        rgb = (int(210 * shade), int(214 * shade), int(224 * shade))
    elif style == "fire":
        core = max(0.0, 1.0 - radius * 1.35) ** 2
        rgb = (255, int(95 + 140 * core), int(20 + 90 * core * core))
        alpha *= 0.75 + 0.25 * core
    else:
        shade = 0.72 + 0.14 * math.sin(u * 4.0 + variant)
        rgb = (int(188 * shade), int(172 * shade), int(148 * shade))
        alpha *= 0.7
    return (rgb[0], rgb[1], rgb[2], int(round(255 * alpha)))


def make_atlas(style: str) -> Image.Image:
    image = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    pixels = image.load()
    for cell in range(GRID * GRID):
        ox = (cell % GRID) * CELL
        oy = (cell // GRID) * CELL
        for y in range(CELL):
            v = (y + 0.5) / CELL * 2.0 - 1.0
            for x in range(CELL):
                u = (x + 0.5) / CELL * 2.0 - 1.0
                pixels[ox + x, oy + y] = cell_pixel(style, cell, u, v)
    return image


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    for style in STYLES:
        path = OUT / (style + ".png")
        make_atlas(style).save(path, format="PNG", optimize=True)
        print("%s: bytes=%d size=%dx%d cells=%d" % (
            path.relative_to(ROOT).as_posix(), path.stat().st_size, SIZE, SIZE, GRID * GRID))


if __name__ == "__main__":
    main()
