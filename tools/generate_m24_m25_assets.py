#!/usr/bin/env python3
"""Generate the M24 / M25 acceptance fixtures (self-authored, deterministic).

  assets/models/animation_layers.glb  a four-joint skinned walker with a walk
      (2.0 s) and a run (1.2 s) loop; each clip carries named event keyframes
      in its glTF extras so the host can register them with mr_clip_event_add
  assets/models/instance_stress.glb   a static prototype at node 0, a skinned
      prototype at node 1, a ground plane and a sway animation; the gates
      expand node 0 to 10,000 instance-group transforms and duplicate node 1
      to 1,000 skinned entities through the public C ABI

Both files are byte-identical across regenerations and need no third-party asset.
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
    ground_plane,
    make_albedo,
    make_ground_albedo,
    quat_from_direction,
    skinned_column,
    write_glb,
)


def r3(value: float) -> float:
    return round(value, 3)


def pbr_material(builder: GltfBuilder, name: str, color, roughness: float,
                 texture=None) -> int:
    pbr: dict = {
        "baseColorFactor": list(color),
        "roughnessFactor": roughness,
        "metallicFactor": 0.0,
    }
    if texture is not None:
        pbr["baseColorTexture"] = {"index": texture}
    return builder.add_material({"name": name, "pbrMetallicRoughness": pbr})


def rotation_z(degrees: float) -> tuple[float, float, float, float]:
    half = math.radians(degrees) * 0.5
    return (0.0, 0.0, math.sin(half), math.cos(half))


def add_sun(builder: GltfBuilder, roots: list[int]) -> None:
    direction = (0.45, -1.0, 0.35)
    sun = builder.add_node("Sun node", rotation=quat_from_direction(direction))
    lamp = builder.add_node("Fill lamp")
    roots.extend((sun, lamp))
    add_punctual_lights(
        builder,
        [
            {"name": "Key sun", "type": "directional",
             "color": [1.0, 0.96, 0.9], "intensity": 2.0},
            {"name": "Fill lamp", "type": "point",
             "color": [0.75, 0.85, 1.0], "intensity": 12.0, "range": 10.0},
        ],
        [
            (0, sun, None, direction),
            (1, lamp, (3.0, 2.5, 3.0), None),
        ],
    )


def common_materials(builder: GltfBuilder):
    albedo = builder.add_texture(
        builder.add_image(make_albedo(), "m24-m25-albedo"),
        builder.add_sampler(),
    )
    ground = builder.add_texture(
        builder.add_image(make_ground_albedo(), "m24-m25-ground"),
        builder.add_sampler(),
    )
    return {
        "floor": pbr_material(builder, "Floor", (0.48, 0.46, 0.42, 1.0), 0.92, ground),
        "body": pbr_material(builder, "Walker body", (0.25, 0.55, 0.85, 1.0), 0.55, albedo),
        "marker": pbr_material(builder, "Reference marker", (0.88, 0.35, 0.18, 1.0), 0.6),
        "prototype": pbr_material(builder, "Static prototype", (0.3, 0.78, 0.45, 1.0), 0.6, albedo),
        "skinned": pbr_material(builder, "Skinned villager", (0.82, 0.68, 0.24, 1.0), 0.65, albedo),
    }


def skinned_walker(builder: GltfBuilder, materials: dict, roots: list[int],
                   center_x: float, height: float, label: str):
    joint_heights = [0.0, height * 0.33, height * 0.66, height]
    positions, normals, uvs, indices, joints, weights = skinned_column(
        center_x, height, joint_heights, base_radius=0.3, segments=12, rings_per_joint=4
    )
    mesh = builder.add_mesh(
        f"{label} mesh", positions, normals, uvs, indices,
        materials["body"], joint_sets=[joints], weight_sets=[weights],
    )
    chain = [builder.add_node(f"{label} root joint", translation=(center_x, 0.0, 0.0))]
    for index in range(1, len(joint_heights)):
        parent = builder.nodes[chain[-1]]
        parent["children"] = [len(builder.nodes)]
        chain.append(builder.add_node(
            f"{label} joint {index}",
            translation=(0.0, r3(joint_heights[index] - joint_heights[index - 1]), 0.0),
        ))
    inverse_binds = []
    for index in range(len(joint_heights)):
        inverse_binds.append([
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            -center_x, -joint_heights[index], 0.0, 1.0,
        ])
    skin = builder.add_skin(chain, inverse_binds)
    mesh_node = builder.add_node(f"{label} skinned mesh", mesh=mesh, skin=skin)
    roots.extend((chain[0], mesh_node))
    return chain


def build_animation_layers() -> None:
    builder = GltfBuilder()
    materials = common_materials(builder)
    roots: list[int] = []
    floor = builder.add_mesh("Floor", *ground_plane(14.0, 7.0), materials["floor"])
    roots.append(builder.add_node("Ground", mesh=floor))
    cube = box(0.45)
    marker = builder.add_mesh("Reference marker", *cube, materials["marker"])
    roots.append(builder.add_node(
        "Static reference", mesh=marker, translation=(2.6, 0.45, 0.0)))

    chain = skinned_walker(builder, materials, roots, 0.0, 2.4, "Walker")

    walk_times = [0.0, 0.5, 1.0, 1.5, 2.0]
    run_times = [0.0, 0.3, 0.6, 0.9, 1.2]
    walk_angles = [
        [0.0, 14.0, 0.0, -14.0, 0.0],
        [0.0, 18.0, 0.0, -18.0, 0.0],
        [0.0, 22.0, 0.0, -22.0, 0.0],
    ]
    run_angles = [
        [0.0, 28.0, 0.0, -28.0, 0.0],
        [0.0, 34.0, 0.0, -34.0, 0.0],
        [0.0, 40.0, 0.0, -40.0, 0.0],
    ]
    for name, times, angles, events in (
        ("walk", walk_times, walk_angles, [
            {"name": "footstep_left", "time": 0.25},
            {"name": "footstep_right", "time": 0.75},
            {"name": "stride_complete", "time": 1.5},
        ]),
        ("run", run_times, run_angles, [
            {"name": "sprint_start", "time": 0.15},
            {"name": "sprint_step", "time": 0.45},
            {"name": "sprint_recover", "time": 0.9},
        ]),
    ):
        tracks = []
        for index in range(1, len(chain)):
            tracks.append({
                "node": chain[index],
                "path": "rotation",
                "times": times,
                "values": [rotation_z(degree) for degree in angles[index - 1]],
            })
        clip = builder.add_animation(name, tracks)
        builder.document_animations = getattr(builder, "document_animations", {})
        builder.document_animations[clip] = events

    add_sun(builder, roots)
    document = builder.document(roots, "mr M24 animation layer fixture")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    for clip, events in getattr(builder, "document_animations", {}).items():
        document["animations"][clip]["extras"] = {"events": events}
    write_glb(document, bytes(builder.binary), MODEL_DIR / "animation_layers.glb")


def build_instance_stress() -> None:
    builder = GltfBuilder()
    materials = common_materials(builder)
    roots: list[int] = []

    # Node 0 is the static prototype: one unit cube with its own primitive.
    cube = box(0.5)
    proto_mesh = builder.add_mesh("Static prototype", *cube, materials["prototype"])
    proto_node = builder.add_node("Static prototype", mesh=proto_mesh)
    roots.append(proto_node)

    # Node 1 is the skinned prototype: its own primitive carries JOINTS_0 /
    # WEIGHTS_0, so mr_instance_group_create refuses it as a static prototype.
    joint_heights = [0.0, 0.7, 1.4, 2.1]
    positions, normals, uvs, indices, joints, weights = skinned_column(
        12.0, 2.1, joint_heights, base_radius=0.24, segments=10, rings_per_joint=3
    )
    skin_mesh = builder.add_mesh(
        "Skinned villager mesh", positions, normals, uvs, indices,
        materials["skinned"], joint_sets=[joints], weight_sets=[weights],
    )
    # Node 1 is the skinned prototype so the gate can name it directly.
    skinned_node = builder.add_node("Skinned villager", mesh=skin_mesh)
    chain = [builder.add_node("Villager root joint", translation=(12.0, 0.0, 0.0))]
    for index in range(1, len(joint_heights)):
        parent = builder.nodes[chain[-1]]
        parent["children"] = [len(builder.nodes)]
        chain.append(builder.add_node(
            f"Villager joint {index}",
            translation=(0.0, r3(joint_heights[index] - joint_heights[index - 1]), 0.0),
        ))
    inverse_binds = []
    for index in range(len(joint_heights)):
        inverse_binds.append([
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            -12.0, -joint_heights[index], 0.0, 1.0,
        ])
    skin = builder.add_skin(chain, inverse_binds)
    builder.nodes[skinned_node]["skin"] = skin
    roots.extend((chain[0], skinned_node))

    floor = builder.add_mesh("Floor", *ground_plane(90.0, 45.0), materials["floor"])
    roots.append(builder.add_node("Ground", mesh=floor))

    sway_times = [0.0, 0.6, 1.2, 1.8, 2.4]
    tracks = []
    for index in range(1, len(chain)):
        tracks.append({
            "node": chain[index],
            "path": "rotation",
            "times": sway_times,
            "values": [rotation_z(degree) for degree in
                       [0.0, 8.0 * index, 0.0, -8.0 * index, 0.0]],
        })
    builder.add_animation("sway", tracks)

    add_sun(builder, roots)
    document = builder.document(roots, "mr M25 instance stress fixture")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "instance_stress.glb")


def main() -> None:
    build_animation_layers()
    build_instance_stress()
    print("generated animation_layers.glb and instance_stress.glb")


if __name__ == "__main__":
    main()
