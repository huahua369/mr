#!/usr/bin/env python3
"""Generate the M21 CSM acceptance scene (self-authored, license-free).

One file comes out of this deterministic pass:

  assets/models/csm_street.glb   a 280 m deep street canyon (>= 200 m of
                                 building rows) with low-angle key sunlight,
                                 awnings, street clutter and alphaMask
                                 crossed-quad vegetation along both sidewalks

Everything is authored here: no network access, no third-party file is read, so
the asset carries the repository's own license. Positions are rounded to
millimetres, so the output is byte-stable across machines.
"""

from __future__ import annotations

import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from generate_test_assets import (  # noqa: E402
    GltfBuilder,
    MODEL_DIR,
    add_punctual_lights,
    box,
    ground_rect,
    make_alpha,
    make_albedo,
    make_ground_albedo,
    quat_from_direction,
    write_glb,
)

# The street runs along -Z: the near end sits at +20 and the far end at -260.
NEAR_Z = 20.0
FAR_Z = -260.0
ROAD_HALF = 6.0
WALK_HALF = 10.5
GROUND_HALF = 40.0
BUILDING_START_Z = 8.0
BUILDING_END_Z = -244.0
MIN_DEPTH = 200.0


def jitter(index: int, salt: int) -> float:
    """Exact [-1, 1) from an integer hash; no libm, so platforms agree."""
    value = (index * 1103515245 + salt * 12345 + 1013904223) & 0x7FFFFFFF
    value = (value ^ (value >> 13)) * 1274126177 & 0x7FFFFFFF
    return ((value % 2001) / 1000.0) - 1.0


def yaw_quat(degrees: float) -> tuple[float, float, float, float]:
    radians = math.radians(degrees)
    return (0.0, math.sin(radians * 0.5), 0.0, math.cos(radians * 0.5))


def crossed_quads(size: float, base_y: float):
    """Three intersecting vertical quads: the cheap foliage silhouette."""
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    indices: list[int] = []
    for degrees in (0.0, 60.0, 120.0):
        radians = math.radians(degrees)
        direction = (math.cos(radians), 0.0, math.sin(radians))
        normal = (-direction[2], 0.0, direction[0])
        base = len(positions)
        for du, dv in ((-1.0, 0.0), (1.0, 0.0), (1.0, 1.0), (-1.0, 1.0)):
            positions.append(
                (
                    round(direction[0] * du * size, 3),
                    round(base_y + dv * size, 3),
                    round(direction[2] * du * size, 3),
                )
            )
            normals.append(normal)
            uvs.append(((du + 1.0) * 0.5, 1.0 - dv))
        indices.extend((base, base + 1, base + 2, base, base + 2, base + 3))
    return positions, normals, uvs, indices


def build_csm_scene():
    builder = GltfBuilder()

    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)
    albedo_tex = builder.add_texture(builder.add_image(make_albedo(), "csm_street albedo"), repeat)
    ground_tex = builder.add_texture(
        builder.add_image(make_ground_albedo(), "csm_street ground"), repeat
    )
    mask_tex = builder.add_texture(builder.add_image(make_alpha(), "csm_street alpha"), clamp)

    def material(
        label: str,
        *,
        texture: int | None = None,
        color: tuple[float, float, float, float] = (0.8, 0.8, 0.8, 1.0),
        roughness: float = 0.7,
        metallic: float = 0.02,
        alpha_mode: str | None = None,
        double_sided: bool = False,
    ) -> int:
        pbr: dict = {
            "baseColorFactor": list(color),
            "metallicFactor": metallic,
            "roughnessFactor": roughness,
        }
        if texture is not None:
            pbr["baseColorTexture"] = {"index": texture}
        definition: dict = {"name": label, "pbrMetallicRoughness": pbr}
        if alpha_mode is not None:
            definition["alphaMode"] = alpha_mode
            if alpha_mode == "MASK":
                definition["alphaCutoff"] = 0.5
        if double_sided:
            definition["doubleSided"] = True
        return builder.add_material(definition)

    facade = material("Street facade", texture=albedo_tex, color=(0.78, 0.72, 0.64, 1.0), roughness=0.8)
    concrete = material("Street concrete", color=(0.58, 0.58, 0.6, 1.0), roughness=0.9)
    asphalt = material("Street asphalt", texture=ground_tex, color=(0.28, 0.29, 0.31, 1.0), roughness=0.95)
    paving = material("Street paving", texture=ground_tex, color=(0.68, 0.65, 0.6, 1.0), roughness=0.85)
    foliage = material(
        "Street foliage",
        texture=mask_tex,
        color=(0.42, 0.78, 0.42, 1.0),
        roughness=0.85,
        alpha_mode="MASK",
        double_sided=True,
    )
    bark = material("Street bark", color=(0.3, 0.22, 0.16, 1.0), roughness=0.9)
    wood = material("Street crate wood", color=(0.58, 0.42, 0.24, 1.0), roughness=0.75)
    cloth = material("Street awning cloth", color=(0.78, 0.3, 0.22, 1.0), roughness=0.7)
    steel = material("Street steel", color=(0.48, 0.52, 0.56, 1.0), metallic=0.7, roughness=0.4)

    cube = box(1.0)
    facade_mesh = builder.add_mesh("Facade block", *cube, facade)
    concrete_mesh = builder.add_mesh("Concrete block", *cube, concrete)
    awning_mesh = builder.add_mesh("Awning", *cube, cloth)
    wood_mesh = builder.add_mesh("Crate", *cube, wood)
    steel_mesh = builder.add_mesh("Post", *cube, steel)
    trunk_mesh = builder.add_mesh("Trunk", *cube, bark)
    foliage_mesh = builder.add_mesh("Foliage", *crossed_quads(2.9, 2.2), foliage)

    roots: list[int] = []
    alpha_mask_primitives = 0
    building_count = 0
    building_min_z = BUILDING_START_Z
    building_max_z = BUILDING_END_Z

    # Ground strips: road centre, two paved sidewalks and two outer plots.
    ground_meshes = [
        (ground_rect(-ROAD_HALF, ROAD_HALF, FAR_Z, NEAR_Z), asphalt, "road"),
        (ground_rect(-WALK_HALF, -ROAD_HALF, FAR_Z, NEAR_Z), paving, "west sidewalk"),
        (ground_rect(ROAD_HALF, WALK_HALF, FAR_Z, NEAR_Z), paving, "east sidewalk"),
        (ground_rect(-GROUND_HALF, -WALK_HALF, FAR_Z, NEAR_Z), concrete, "west plot"),
        (ground_rect(WALK_HALF, GROUND_HALF, FAR_Z, NEAR_Z), concrete, "east plot"),
    ]
    for geometry, mat, label in ground_meshes:
        mesh = builder.add_mesh(f"Ground {label}", *geometry, mat)
        roots.append(builder.add_node(f"Ground {label}", mesh=mesh))

    # Building rows on both sides of the canyon.
    for side_index, side in enumerate((-1.0, 1.0)):
        cursor = BUILDING_START_Z
        index = 0
        while cursor > BUILDING_END_Z:
            length = 9.0 + ((index * 7 + side_index * 3) % 5) * 1.5
            gap = 0.6 + ((index * 3 + side_index) % 4) * 0.2
            depth = length - gap
            if cursor - length < BUILDING_END_Z:
                length = cursor - BUILDING_END_Z
                depth = length - gap * 0.5
            width = 10.0 + ((index * 5 + side_index * 2) % 3) * 1.5
            height = 7.0 + ((index * 11 + side_index * 4) % 6) * 1.8
            center_z = cursor - length * 0.5
            center_x = side * (WALK_HALF + width * 0.5)
            mesh = facade_mesh if (index + side_index) % 3 != 0 else concrete_mesh
            roots.append(
                builder.add_node(
                    f"{'West' if side < 0 else 'East'} building {index}",
                    mesh=mesh,
                    translation=(round(center_x, 3), round(height * 0.5, 3), round(center_z, 3)),
                    scale=(round(width * 0.5, 3), round(height * 0.5, 3), round(depth * 0.5, 3)),
                )
            )
            if index % 3 == 0:
                awning_depth = min(depth * 0.55, 4.2)
                awning_x = side * (WALK_HALF - 0.75)
                roots.append(
                    builder.add_node(
                        f"{'West' if side < 0 else 'East'} awning {index}",
                        mesh=awning_mesh,
                        translation=(round(awning_x, 3), 3.4, round(center_z, 3)),
                        scale=(1.1, 0.12, round(awning_depth * 0.5, 3)),
                    )
                )
            building_min_z = min(building_min_z, cursor - length)
            building_max_z = max(building_max_z, cursor)
            cursor -= length + gap
            index += 1
            building_count += 1

    # AlphaMask vegetation along both sidewalks: crossed quads on a bark trunk.
    tree_index = 0
    z = 4.0
    while z > -238.0:
        for side_index, side in enumerate((-1.0, 1.0)):
            x = side * (ROAD_HALF + 1.55)
            tree_z = z - side_index * 1.35
            scale = 0.86 + ((tree_index * 3) % 5) * 0.06
            yaw = yaw_quat(round(jitter(tree_index, 7 + side_index) * 180.0, 2))
            roots.append(
                builder.add_node(
                    f"Tree trunk {tree_index}",
                    mesh=trunk_mesh,
                    translation=(round(x, 3), 1.55, round(tree_z, 3)),
                    rotation=yaw,
                    scale=(0.17, 1.55, 0.17),
                )
            )
            roots.append(
                builder.add_node(
                    f"Tree foliage {tree_index}",
                    mesh=foliage_mesh,
                    translation=(round(x, 3), 0.9, round(tree_z, 3)),
                    rotation=yaw,
                    scale=(round(scale, 3), round(scale, 3), round(scale, 3)),
                )
            )
            alpha_mask_primitives += 1
            tree_index += 1
        z -= 13.5

    # Street clutter: crates down the carriageway and steel posts on the kerbs.
    clutter = [
        (-3.2, -9.0, 0.45),
        (2.4, -17.0, 0.42),
        (-1.1, -27.5, 0.5),
        (3.6, -38.0, 0.44),
        (-3.8, -52.0, 0.48),
        (1.5, -71.0, 0.46),
        (-2.6, -96.0, 0.5),
        (3.1, -128.0, 0.45),
    ]
    for index, (x, crate_z, half) in enumerate(clutter):
        roots.append(
            builder.add_node(
                f"Crate {index}",
                mesh=wood_mesh,
                translation=(x, round(half, 3), crate_z),
                rotation=yaw_quat(round(18.0 * index, 1)),
                scale=(half, half, half),
            )
        )
    for index, post_z in enumerate((0.0, -24.0, -48.0, -72.0, -96.0, -120.0)):
        side = -1.0 if index % 2 == 0 else 1.0
        roots.append(
            builder.add_node(
                f"Post {index}",
                mesh=steel_mesh,
                translation=(side * 5.55, 1.3, post_z),
                scale=(0.06, 1.3, 0.06),
            )
        )

    # Low-angle key sun so building and tree shadows stretch across the street.
    sun_direction = (0.55, -0.6, 0.45)
    sun = builder.add_node("Key sun", rotation=quat_from_direction(sun_direction))
    roots.append(sun)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.95, 0.86], "intensity": 3.2}],
        [(0, sun, None, sun_direction)],
    )

    document = builder.document(roots, "mr M21 CSM street fixture")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensionsRequired"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    depth = building_max_z - building_min_z
    stats = {
        "bytes": None,
        "nodes": len(document["nodes"]),
        "meshes": len(document["meshes"]),
        "materials": len(document["materials"]),
        "images": len(document["images"]),
        "buildings": building_count,
        "trees": tree_index,
        "alphaMask primitives": alpha_mask_primitives,
        "building span m": round(depth, 3),
        "ground depth m": round(NEAR_Z - FAR_Z, 3),
    }
    triangles = 0
    for node in document["nodes"]:
        if "mesh" in node:
            primitive = document["meshes"][node["mesh"]]["primitives"][0]
            accessor = document["accessors"][primitive["indices"]]
            triangles += accessor["count"] // 3
    stats["triangles"] = triangles
    return document, bytes(builder.binary), stats, depth


def main() -> int:
    document, binary, stats, depth = build_csm_scene()
    if depth < MIN_DEPTH:
        raise SystemExit(f"csm_street: building span {depth:.1f} m is below {MIN_DEPTH:.0f} m")
    path = MODEL_DIR / "csm_street.glb"
    write_glb(document, binary, path)
    stats["bytes"] = path.stat().st_size
    print("csm_street:")
    for key in (
        "bytes",
        "nodes",
        "meshes",
        "materials",
        "images",
        "buildings",
        "trees",
        "alphaMask primitives",
        "triangles",
        "building span m",
        "ground depth m",
    ):
        print(f"  {key}: {stats[key]:,}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
