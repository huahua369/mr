#!/usr/bin/env python3
"""Generate the M22 terrain fixtures and splat layer textures (self-authored).

Everything is authored here from deterministic math; no network is used and no
third-party file is read, so the outputs carry the repository's own license.

Outputs:
  assets/terrain/terrain_flat.tbin       flat 201x201 height field
  assets/terrain/terrain_steep.tbin      steep 201x201 slope
  assets/terrain/terrain_blended.tbin    gentle rolling blend terrain
  assets/terrain/terrain_mountain.tbin   mountain peaks
  assets/textures/terrain_*_albedo.png   four splat layer albedos
  assets/textures/terrain_*_normal.png   four splat layer normal maps
  assets/models/terrain_village.glb      200 m village on the blended fixture

The .tbin fixture format is one little-endian stream:

  char[4]  magic "MTR1"
  uint32   height_width, height_height, splat_width, splat_height
  uint32   layer_count (4), reserved (0)
  float    spacing, origin_x, origin_z
  float    layer_tiling[4], layer_roughness[4]
  float    heights[height_width * height_height]           row-major, X fastest
  uint8    splat[splat_width * splat_height * 4]           RGBA8, X fastest
"""

from __future__ import annotations

import io
import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from PIL import Image, ImageDraw  # noqa: E402

from generate_test_assets import (  # noqa: E402
    GltfBuilder,
    MODEL_DIR,
    add_punctual_lights,
    box,
    make_albedo,
    quat_from_direction,
    write_glb,
)

ROOT = Path(__file__).resolve().parents[1]
TERRAIN_DIR = ROOT / "assets" / "terrain"
TEXTURE_DIR = ROOT / "assets" / "textures"

WIDTH = 201
HEIGHT = 201
SPACING = 1.0
ORIGIN_X = -100.0
ORIGIN_Z = -100.0
SPLAT_W = 256
SPLAT_H = 256
LAYER_COUNT = 4
TILING = [4.0, 4.0, 4.0, 4.0]
ROUGHNESS = [0.90, 0.82, 0.78, 0.55]
LAYER_NAMES = ("grass", "rock", "sand", "snow")


def hash01(ix: int, iy: int, salt: int) -> float:
    value = (ix * 374761393 + iy * 668265263 + salt * 2147483647) & 0xFFFFFFFF
    value = ((value ^ (value >> 13)) * 1274126177) & 0xFFFFFFFF
    value ^= value >> 16
    return (value & 0xFFFF) / 65535.0


def smooth_height(name: str, x: float, z: float) -> float:
    if name == "flat":
        return 0.0
    if name == "steep":
        return 0.32 * (x + 100.0) + 2.2 * math.sin((z + 100.0) * 0.055) + 6.0
    if name == "blended":
        return (
            2.0 * math.sin(x * 0.05) * math.cos(z * 0.045)
            + 1.2 * math.cos((x + z) * 0.03)
            + 0.015 * (x + 100.0)
        )
    if name == "mountain":
        dx = x + 42.0
        dz = z - 18.0
        peak_a = 27.0 * math.exp(-(dx * dx + dz * dz) / 1400.0)
        ex = x - 52.0
        ez = z + 46.0
        peak_b = 19.0 * math.exp(-(ex * ex + ez * ez) / 900.0)
        ridge = 5.0 * math.sin(x * 0.09) * math.sin(z * 0.08) + 3.0
        return peak_a + peak_b + ridge
    raise ValueError(name)


def splat_weights(name: str, x: float, z: float) -> tuple[float, float, float, float]:
    if name == "flat":
        t = 0.5 + 0.5 * math.sin(x * 0.04) * math.cos(z * 0.037)
        return (0.55 + 0.15 * t, 0.0, 0.25 + 0.15 * (1.0 - t), 0.05)
    if name == "steep":
        t = 0.5 + 0.5 * math.sin(x * 0.03 + z * 0.021)
        return (0.35 * t, 0.65 - 0.25 * t, 0.0, 0.05 + 0.15 * (1.0 - t))
    if name == "blended":
        a = 0.5 + 0.5 * math.sin((x + 100.0) * 0.041)
        b = 0.5 + 0.5 * math.cos((z + 100.0) * 0.037)
        grass = (1.0 - a) * (1.0 - b) + 0.05
        rock = a * (1.0 - b) + 0.05
        sand = (1.0 - a) * b + 0.05
        snow = a * b + 0.05
        total = grass + rock + sand + snow
        return (grass / total, rock / total, sand / total, snow / total)
    if name == "mountain":
        h = smooth_height(name, x, z)
        snow = max(0.0, min(1.0, (h - 16.0) / 10.0))
        rock = max(0.0, min(1.0, (h - 6.0) / 9.0)) * (1.0 - snow)
        grass = max(0.0, 1.0 - rock - snow)
        t = 0.5 + 0.5 * math.sin(x * 0.06 + z * 0.05)
        return (grass * (0.8 + 0.2 * t), rock, 0.04 * (1.0 - snow), snow + 0.03)
    raise ValueError(name)


def normalized_weights(name: str, x: float, z: float) -> tuple[int, int, int, int]:
    weights = splat_weights(name, x, z)
    total = sum(weights)
    out = []
    for value in weights:
        out.append(max(0, min(255, int(round(255.0 * value / total)))))
    return out[0], out[1], out[2], out[3]


def write_fixture(name: str) -> None:
    heights: list[float] = []
    min_h = math.inf
    max_h = -math.inf
    for iz in range(HEIGHT):
        z = ORIGIN_Z + iz * SPACING
        for ix in range(WIDTH):
            x = ORIGIN_X + ix * SPACING
            height = smooth_height(name, x, z)
            heights.append(round(height, 4))
            min_h = min(min_h, height)
            max_h = max(max_h, height)
    splat = bytearray(SPLAT_W * SPLAT_H * 4)
    offset = 0
    for iz in range(SPLAT_H):
        z = ORIGIN_Z + 200.0 * (iz + 0.5) / SPLAT_H
        for ix in range(SPLAT_W):
            x = ORIGIN_X + 200.0 * (ix + 0.5) / SPLAT_W
            r, g, b, a = normalized_weights(name, x, z)
            splat[offset : offset + 4] = bytes((r, g, b, a))
            offset += 4

    header = struct.pack(
        "<4sIIIIIIfff",
        b"MTR1",
        WIDTH,
        HEIGHT,
        SPLAT_W,
        SPLAT_H,
        LAYER_COUNT,
        0,
        SPACING,
        ORIGIN_X,
        ORIGIN_Z,
    )
    header += struct.pack("<4f", *TILING)
    header += struct.pack("<4f", *ROUGHNESS)
    payload = header + struct.pack("<%df" % len(heights), *heights) + bytes(splat)
    path = TERRAIN_DIR / f"terrain_{name}.tbin"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)
    print(
        f"terrain_{name}.tbin: bytes={len(payload)} height={WIDTH}x{HEIGHT} "
        f"splat={SPLAT_W}x{SPLAT_H} min={min_h:.2f} max={max_h:.2f}"
    )


def make_layer_texture(layer: int, *, normal: bool) -> bytes:
    size = 128
    image = Image.new("RGB", (size, size))
    pixels = image.load()
    base_colors = [
        (62, 118, 58),
        (122, 122, 126),
        (188, 166, 116),
        (226, 232, 240),
    ]
    base = base_colors[layer]
    frequency = (5.0, 4.0, 6.0, 3.0)[layer]
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / size
            v = (y + 0.5) / size
            if normal:
                ripple = (0.035, 0.06, 0.025, 0.02)[layer]
                wave_u = math.cos(2.0 * math.pi * frequency * u) * math.sin(
                    2.0 * math.pi * frequency * v
                )
                wave_v = math.sin(2.0 * math.pi * frequency * u) * math.cos(
                    2.0 * math.pi * frequency * v
                )
                nx = -wave_u * ripple * frequency
                ny = -wave_v * ripple * frequency
                nz = 1.0
                length = math.sqrt(nx * nx + ny * ny + nz * nz)
                pixels[x, y] = (
                    int((nx / length * 0.5 + 0.5) * 255),
                    int((ny / length * 0.5 + 0.5) * 255),
                    int((nz / length * 0.5 + 0.5) * 255),
                )
            else:
                grain = (hash01(x // 2, y // 2, layer) - 0.5) * 34.0
                tile = 12.0 if ((x // 16 + y // 16 + layer) % 2 == 0) else -12.0
                seam = -22.0 if (x % 32 == 0 or y % 32 == 0) else 0.0
                shade = grain + tile + seam
                pixels[x, y] = (
                    max(0, min(255, int(base[0] + shade))),
                    max(0, min(255, int(base[1] + shade))),
                    max(0, min(255, int(base[2] + shade))),
                )
    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def write_textures() -> None:
    TEXTURE_DIR.mkdir(parents=True, exist_ok=True)
    for layer, name in enumerate(LAYER_NAMES):
        for kind, normal in (("albedo", False), ("normal", True)):
            payload = make_layer_texture(layer, normal=normal)
            path = TEXTURE_DIR / f"terrain_{name}_{kind}.png"
            path.write_bytes(payload)
            print(f"{path.relative_to(ROOT)}: bytes={len(payload)}")


def building_placement(index: int) -> tuple[float, float, float, float, float]:
    """Deterministic 5x4 street-grid of 20 grounded buildings."""
    col = index % 5
    row = index // 5
    x = -72.0 + col * 36.0 + ((row * 7 + col * 3) % 5 - 2) * 1.6
    z = -66.0 + row * 44.0 + ((row * 5 + col * 2) % 5 - 2) * 2.0
    width = 6.0 + ((index * 3) % 4) * 1.0
    depth = 6.0 + ((index * 5 + 2) % 4) * 1.0
    height = 5.0 + ((index * 7) % 6) * 1.4
    return x, z, width, depth, height


def terrain_corner_min(x: float, z: float, width: float, depth: float) -> float:
    values = []
    for dx in (-width * 0.5, width * 0.5):
        for dz in (-depth * 0.5, depth * 0.5):
            values.append(smooth_height("blended", x + dx, z + dz))
    return min(values)


def build_village() -> tuple[dict, bytes, dict]:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)
    facade_tex = builder.add_texture(builder.add_image(make_albedo(), "village facade"), repeat)

    def material(
        label: str,
        color: tuple[float, float, float, float],
        roughness: float,
        metallic: float = 0.02,
        texture: int | None = None,
    ) -> int:
        pbr: dict = {
            "baseColorFactor": list(color),
            "metallicFactor": metallic,
            "roughnessFactor": roughness,
        }
        if texture is not None:
            pbr["baseColorTexture"] = {"index": texture}
        return builder.add_material({"name": label, "pbrMetallicRoughness": pbr})

    facade = material("Village facade", (0.82, 0.76, 0.68, 1.0), 0.82, texture=facade_tex)
    roof = material("Village roof", (0.48, 0.28, 0.22, 1.0), 0.76)
    villager = material("Village villager", (0.28, 0.42, 0.62, 1.0), 0.8)
    trunk = material("Village trunk", (0.34, 0.25, 0.17, 1.0), 0.9)
    leaf = material("Village leaf", (0.28, 0.58, 0.30, 1.0), 0.88)
    stone = material("Village stone", (0.56, 0.56, 0.58, 1.0), 0.85)

    cube = box(1.0)
    building_mesh = builder.add_mesh("Village building", *cube, facade)
    roof_mesh = builder.add_mesh("Village roof", *cube, roof)
    villager_mesh = builder.add_mesh("Village villager", *cube, villager)
    trunk_mesh = builder.add_mesh("Village trunk", *cube, trunk)
    leaf_mesh = builder.add_mesh("Village leaf", *cube, leaf)
    stone_mesh = builder.add_mesh("Village stone", *cube, stone)

    roots: list[int] = []
    # 20 buildings grounded on the blended terrain fixture.
    for index in range(20):
        x, z, width, depth, height = building_placement(index)
        base = terrain_corner_min(x, z, width, depth) - 0.15
        roots.append(
            builder.add_node(
                f"Building {index}",
                mesh=building_mesh if index % 3 else roof_mesh,
                translation=(round(x, 3), round(base + height * 0.5, 3), round(z, 3)),
                scale=(round(width * 0.5, 3), round(height * 0.5, 3), round(depth * 0.5, 3)),
            )
        )
        roots.append(
            builder.add_node(
                f"Roof {index}",
                mesh=roof_mesh,
                translation=(round(x, 3), round(base + height + 0.35, 3), round(z, 3)),
                scale=(round(width * 0.55, 3), 0.35, round(depth * 0.55, 3)),
            )
        )

    # 100 villagers along the lanes.
    for index in range(100):
        lane = index % 10
        x = -88.0 + lane * 19.0 + ((index * 7) % 5 - 2) * 0.7
        z = -82.0 + (index // 10) * 16.0 + ((index * 3) % 5 - 2) * 0.8
        ground = smooth_height("blended", x, z)
        roots.append(
            builder.add_node(
                f"Villager {index}",
                mesh=villager_mesh,
                translation=(round(x, 3), round(ground + 0.85, 3), round(z, 3)),
                scale=(0.22, 0.85, 0.22),
            )
        )

    # 120 trees scattered around the village perimeter.
    for index in range(120):
        ring = index % 3
        angle = index * 2.399963229728653
        radius = 58.0 + ring * 15.0 + ((index * 11) % 7)
        x = max(-96.0, min(96.0, math.cos(angle) * radius))
        z = max(-96.0, min(96.0, math.sin(angle) * radius))
        ground = smooth_height("blended", x, z)
        roots.append(
            builder.add_node(
                f"Tree {index}",
                mesh=trunk_mesh,
                translation=(round(x, 3), round(ground + 1.4, 3), round(z, 3)),
                scale=(0.18, 1.4, 0.18),
            )
        )
        roots.append(
            builder.add_node(
                f"Leaf {index}",
                mesh=leaf_mesh,
                translation=(round(x, 3), round(ground + 3.4, 3), round(z, 3)),
                scale=(1.25, 0.95, 1.25),
            )
        )

    # A stone well and six posts mark the square.
    center_ground = smooth_height("blended", 0.0, 0.0)
    roots.append(
        builder.add_node(
            "Village well",
            mesh=stone_mesh,
            translation=(0.0, round(center_ground + 0.5, 3), 0.0),
            scale=(1.4, 0.5, 1.4),
        )
    )
    for index in range(6):
        angle = index * (math.pi * 2.0 / 6.0)
        x = math.cos(angle) * 7.5
        z = math.sin(angle) * 7.5
        ground = smooth_height("blended", x, z)
        roots.append(
            builder.add_node(
                f"Square post {index}",
                mesh=stone_mesh,
                translation=(round(x, 3), round(ground + 0.8, 3), round(z, 3)),
                scale=(0.25, 0.8, 0.25),
            )
        )

    # Key sun plus twelve local point lights so Forward+ owns the village.
    sun_dir = (0.52, -0.62, 0.42)
    sun_node = builder.add_node("Village sun", rotation=quat_from_direction(sun_dir))
    roots.append(sun_node)
    lights: list[dict] = [
        {
            "name": "Village sun",
            "type": "directional",
            "color": [1.0, 0.95, 0.86],
            "intensity": 3.0,
        }
    ]
    instances: list[tuple[int, int, tuple[float, float, float] | None, tuple[float, float, float] | None]] = [
        (0, sun_node, None, sun_dir)
    ]
    for index in range(12):
        col = index % 4
        row = index // 4
        x = -54.0 + col * 36.0
        z = -44.0 + row * 44.0
        ground = smooth_height("blended", x, z)
        node = builder.add_node(f"Village lamp {index}")
        roots.append(node)
        if index % 2 == 0:
            light = {
                "name": f"Village lamp {index}",
                "type": "point",
                "color": [1.0, 0.72, 0.4] if index % 4 == 0 else [0.55, 0.72, 1.0],
                "intensity": 55.0,
                "range": 22.0,
            }
        else:
            light = {
                "name": f"Village lamp {index}",
                "type": "spot",
                "color": [1.0, 0.85, 0.65],
                "intensity": 90.0,
                "range": 26.0,
                "spot": {"innerConeAngle": 0.4, "outerConeAngle": 0.85},
            }
        lights.append(light)
        instances.append(
            (
                len(lights) - 1,
                node,
                (round(x, 3), round(ground + 4.2, 3), round(z, 3)),
                (0.0, -1.0, 0.0),
            )
        )
    add_punctual_lights(builder, lights, instances)

    document = builder.document(roots, "mr M22 terrain village fixture")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensionsRequired"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    triangles = 0
    for node in document["nodes"]:
        if "mesh" in node:
            primitive = document["meshes"][node["mesh"]]["primitives"][0]
            accessor = document["accessors"][primitive["indices"]]
            triangles += accessor["count"] // 3
    stats = {
        "bytes": None,
        "nodes": len(document["nodes"]),
        "meshes": len(document["meshes"]),
        "materials": len(document["materials"]),
        "images": len(document["images"]),
        "buildings": 20,
        "villagers": 100,
        "trees": 120,
        "lights": len(lights),
        "triangles": triangles,
    }
    return document, bytes(builder.binary), stats


def main() -> int:
    print("terrain fixtures:")
    for name in ("flat", "steep", "blended", "mountain"):
        write_fixture(name)
    print("terrain layer textures:")
    write_textures()
    document, binary, stats = build_village()
    path = MODEL_DIR / "terrain_village.glb"
    write_glb(document, binary, path)
    stats["bytes"] = path.stat().st_size
    print("terrain_village.glb:")
    for key in (
        "bytes",
        "nodes",
        "meshes",
        "materials",
        "images",
        "buildings",
        "villagers",
        "trees",
        "lights",
        "triangles",
    ):
        print(f"  {key}: {stats[key]:,}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
