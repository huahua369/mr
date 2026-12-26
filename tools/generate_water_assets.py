#!/usr/bin/env python3
"""Generate the M27 water acceptance fixtures (self-authored, deterministic).

Three glTF scenes share one closed-form heightfield writer, so every run emits
byte-identical files and no third-party asset is involved:

  assets/models/water_river.glb  winding channel, curved banks, riverside
                                 buildings and a half-submerged tree
  assets/models/water_lake.glb   raised mountain basin (water level 3 m),
                                 shoreline cabin and a half-submerged tree
  assets/models/water_coast.glb  wide sandy beach sloping into the sea,
                                 coastal building and a half-submerged tree

The host supplies the XZ water rectangle and level via --water / --water-level;
these fixtures provide only the fixed geometry that gives the water a real bed,
shoreline and waterline intersections.
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from generate_test_assets import (  # noqa: E402
    MODEL_DIR,
    GltfBuilder,
    add_punctual_lights,
    box,
    make_albedo,
    make_ground_albedo,
    quat_from_direction,
    write_glb,
)

SUN_DIRECTION = (0.55, -0.6, 0.45)


def r3(value: float) -> float:
    return round(value, 3)


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def heightfield(
    min_x: float, max_x: float, min_z: float, max_z: float,
    step: float, height_at,
):
    """Deterministic indexed terrain grid with per-vertex smooth normals."""
    nx = int(round((max_x - min_x) / step)) + 1
    nz = int(round((max_z - min_z) / step)) + 1
    positions = []
    uvs = []
    for iz in range(nz):
        z = min_z + iz * step
        for ix in range(nx):
            x = min_x + ix * step
            positions.append((r3(x), r3(height_at(x, z)), r3(z)))
            uvs.append((r3(ix / (nx - 1) * 8.0), r3(iz / (nz - 1) * 8.0)))
    normals = []
    for iz in range(nz):
        for ix in range(nx):
            xm = positions[iz * nx + max(0, ix - 1)]
            xp = positions[iz * nx + min(nx - 1, ix + 1)]
            zm = positions[max(0, iz - 1) * nx + ix]
            zp = positions[min(nz - 1, iz + 1) * nx + ix]
            dx = (xp[1] - xm[1]) / (xp[0] - xm[0])
            dz = (zp[1] - zm[1]) / (zp[2] - zm[2])
            length = math.sqrt(dx * dx + 1.0 + dz * dz)
            normals.append((r3(-dx / length), r3(1.0 / length), r3(-dz / length)))
    indices = []
    for iz in range(nz - 1):
        for ix in range(nx - 1):
            a = iz * nx + ix
            b = a + 1
            c = a + nx
            d = c + 1
            indices.extend((a, c, b, b, c, d))
    return positions, normals, uvs, indices


def crossed_quads(size: float, base_y: float):
    """Three intersecting vertical quads for the half-submerged tree canopy."""
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    indices: list[int] = []
    for degrees in (0.0, 60.0, 120.0):
        radians = math.radians(degrees)
        direction = (math.cos(radians), 0.0, math.sin(radians))
        normal = r3(-direction[2]), 0.0, r3(direction[0])
        base = len(positions)
        for du, dv in ((-1.0, 0.0), (1.0, 0.0), (1.0, 1.0), (-1.0, 1.0)):
            positions.append((
                r3(direction[0] * du * size),
                r3(base_y + dv * size),
                r3(direction[2] * du * size),
            ))
            normals.append(normal)
            uvs.append(((du + 1.0) * 0.5, 1.0 - dv))
        indices.extend((base, base + 1, base + 2, base, base + 2, base + 3))
    return positions, normals, uvs, indices


def pbr_material(builder: GltfBuilder, name: str, color, roughness: float,
                 texture=None, alpha_mode: str | None = None,
                 double_sided: bool = False) -> int:
    pbr: dict = {
        "baseColorFactor": list(color),
        "roughnessFactor": roughness,
        "metallicFactor": 0.0,
    }
    if texture is not None:
        pbr["baseColorTexture"] = {"index": texture}
    material: dict = {"name": name, "pbrMetallicRoughness": pbr}
    if alpha_mode:
        material["alphaMode"] = alpha_mode
    if double_sided:
        material["doubleSided"] = True
    return builder.add_material(material)


def finish_document(builder: GltfBuilder, roots: list[int], name: str) -> dict:
    document = builder.document(roots, name)
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensionsRequired"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    return document


def add_sun(builder: GltfBuilder, roots: list[int], direction) -> None:
    sun = builder.add_node("Key sun", rotation=quat_from_direction(direction))
    roots.append(sun)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.95, 0.86], "intensity": 3.2}],
        [(0, sun, None, direction)],
    )


def add_tree(builder: GltfBuilder, roots: list[int], x: float, y: float, z: float,
             trunk_mesh: int, foliage_mesh: int, label: str) -> None:
    roots.append(builder.add_node(
        f"{label} trunk", mesh=trunk_mesh,
        translation=(r3(x), r3(y + 1.4), r3(z)), scale=(0.22, 2.0, 0.22),
    ))
    roots.append(builder.add_node(
        f"{label} canopy", mesh=foliage_mesh,
        translation=(r3(x), r3(y), r3(z)),
    ))


def common_meshes(builder: GltfBuilder):
    albedo = builder.add_texture(
        builder.add_image(make_albedo(), "water-albedo"),
        builder.add_sampler(),
    )
    ground = builder.add_texture(
        builder.add_image(make_ground_albedo(), "water-ground"),
        builder.add_sampler(),
    )
    mask = builder.add_texture(
        builder.add_image(make_albedo(), "water-foliage"),
        builder.add_sampler(),
    )
    stone = pbr_material(builder, "Water stone", (0.62, 0.58, 0.5, 1.0), 0.9, ground)
    sand = pbr_material(builder, "Water sand", (0.84, 0.76, 0.58, 1.0), 0.94, ground)
    bed = pbr_material(builder, "Water riverbed", (0.32, 0.3, 0.24, 1.0), 0.95, ground)
    facade = pbr_material(builder, "Water facade", (0.8, 0.73, 0.65, 1.0), 0.78, albedo)
    roof = pbr_material(builder, "Water roof", (0.45, 0.22, 0.19, 1.0), 0.82)
    bark = pbr_material(builder, "Water bark", (0.28, 0.2, 0.14, 1.0), 0.9)
    foliage = pbr_material(
        builder, "Water foliage", (0.38, 0.72, 0.4, 1.0), 0.85, mask,
        alpha_mode="MASK", double_sided=True,
    )
    cube = box(1.0)
    return {
        "stone": stone, "sand": sand, "bed": bed, "facade": facade,
        "roof": roof, "bark": bark, "foliage": foliage,
        "trunk": builder.add_mesh("Tree trunk", *cube, bark),
        "canopy": builder.add_mesh("Tree canopy", *crossed_quads(2.8, 2.0), foliage),
        "building": builder.add_mesh("Waterside building", *cube, facade),
        "roof_mesh": builder.add_mesh("Waterside roof", *cube, roof),
        "cube": cube,
    }


def add_building(builder: GltfBuilder, roots: list[int], meshes: dict,
                 x: float, y: float, z: float, width: float, height: float,
                 depth: float, label: str) -> None:
    roots.append(builder.add_node(
        f"{label} body", mesh=meshes["building"],
        translation=(r3(x), r3(y + height * 0.5), r3(z)),
        scale=(r3(width * 0.5), r3(height * 0.5), r3(depth * 0.5)),
    ))
    roots.append(builder.add_node(
        f"{label} roof", mesh=meshes["roof_mesh"],
        translation=(r3(x), r3(y + height + 0.3), r3(z)),
        scale=(r3(width * 0.55), 0.3, r3(depth * 0.55)),
    ))


def build_river() -> tuple[dict, bytes, dict]:
    builder = GltfBuilder()
    meshes = common_meshes(builder)
    roots: list[int] = []

    def river_center(z: float) -> float:
        return 8.0 * math.sin(z / 22.0)

    def height_at(x: float, z: float) -> float:
        distance = abs(x - river_center(z))
        bank = smoothstep(5.0, 9.0, distance)
        return r3(-2.4 + 3.8 * bank)

    terrain = heightfield(-40.0, 40.0, -70.0, 50.0, 2.0, height_at)
    mat = builder.add_material({
        "name": "River valley",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.56, 0.55, 0.48, 1.0],
            "roughnessFactor": 0.93,
        },
    })
    roots.append(builder.add_node(
        "River valley terrain", mesh=builder.add_mesh("River valley", *terrain, mat),
    ))
    for index, z in enumerate((32.0, 6.0, -22.0, -48.0)):
        side = -1.0 if index % 2 == 0 else 1.0
        add_building(
            builder, roots, meshes,
            river_center(z) + side * 16.0, 1.4, z, 8.0, 7.0 + index, 9.0,
            f"Riverside house {index}",
        )
    add_tree(builder, roots, river_center(-10.0) - 4.5, -0.9, -10.0,
             meshes["trunk"], meshes["canopy"], "Half-submerged riverside tree")
    add_sun(builder, roots, SUN_DIRECTION)
    return finish_document(builder, roots, "mr M27 river fixture"), bytes(builder.binary), {}


def build_lake() -> tuple[dict, bytes, dict]:
    builder = GltfBuilder()
    meshes = common_meshes(builder)
    roots: list[int] = []

    def height_at(x: float, z: float) -> float:
        radius = math.hypot(x, z + 10.0)
        rim = smoothstep(20.0, 34.0, radius)
        return r3(-3.0 + 8.6 * rim + 0.4 * math.sin(x / 7.0) * rim)

    terrain = heightfield(-45.0, 45.0, -60.0, 40.0, 2.0, height_at)
    mat = builder.add_material({
        "name": "Mountain lake terrain",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.48, 0.51, 0.44, 1.0],
            "roughnessFactor": 0.94,
        },
    })
    roots.append(builder.add_node(
        "Mountain lake terrain", mesh=builder.add_mesh("Mountain lake", *terrain, mat),
    ))
    add_building(builder, roots, meshes, 28.0, 5.2, -10.0, 9.0, 6.0, 8.0, "Lakeside cabin")
    add_building(builder, roots, meshes, -27.0, 5.4, -26.0, 7.0, 5.0, 7.0, "Lakeside shed")
    add_tree(builder, roots, 18.5, 2.4, -10.0,
             meshes["trunk"], meshes["canopy"], "Half-submerged lakeside tree")
    add_sun(builder, roots, SUN_DIRECTION)
    return finish_document(builder, roots, "mr M27 lake fixture"), bytes(builder.binary), {}


def build_coast() -> tuple[dict, bytes, dict]:
    builder = GltfBuilder()
    meshes = common_meshes(builder)
    roots: list[int] = []

    def height_at(x: float, z: float) -> float:
        slope = smoothstep(-36.0, 36.0, x)
        return r3(-3.6 + 6.6 * slope + 0.35 * math.sin(z / 14.0))

    terrain = heightfield(-50.0, 50.0, -65.0, 65.0, 2.5, height_at)
    mat = builder.add_material({
        "name": "Coastal beach",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.86, 0.78, 0.6, 1.0],
            "roughnessFactor": 0.95,
        },
    })
    roots.append(builder.add_node(
        "Coastal beach terrain", mesh=builder.add_mesh("Coastal beach", *terrain, mat),
    ))
    add_building(builder, roots, meshes, 34.0, 2.8, -8.0, 10.0, 8.0, 12.0, "Coastal villa")
    add_building(builder, roots, meshes, 30.0, 2.6, 20.0, 7.0, 5.5, 8.0, "Boathouse")
    add_tree(builder, roots, 8.0, -0.9, 5.0,
             meshes["trunk"], meshes["canopy"], "Half-submerged coastal tree")
    add_sun(builder, roots, SUN_DIRECTION)
    return finish_document(builder, roots, "mr M27 coast fixture"), bytes(builder.binary), {}


def main() -> int:
    for name, build in (("water_river", build_river),
                        ("water_lake", build_lake),
                        ("water_coast", build_coast)):
        document, binary, _ = build()
        path = MODEL_DIR / f"{name}.glb"
        write_glb(document, binary, path)
        print(f"{name}: {path.stat().st_size:,} B, "
              f"{len(document['nodes'])} nodes, {len(document['meshes'])} meshes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
