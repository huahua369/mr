#!/usr/bin/env python3
"""Generate the M3-10 large-scale benchmark scenes (self-authored, license-free).

Four files come out of one deterministic pass:

  assets/models/scale_block.glb         the primary street-block benchmark
  assets/models/scale_block_lod0.glb    its MSFT_lod-free twin for the `--no-lod`
                                        byte-exact gate (lights are kept)
  assets/models/scale_block_small.glb   the same composition at 1/4 density
  assets/models/scale_block_small_lod0.glb  the twin of that smaller arm

Everything is authored here: no network access, no third-party file is read, so
the assets carry the repository's own license. Layout comes from an integer hash
and positions snap to millimetres, so the output is byte-stable across machines.
"""

from __future__ import annotations

import copy
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from generate_test_assets import (  # noqa: E402
    GltfBuilder,
    MODEL_DIR,
    add_lod_chain,
    add_punctual_lights,
    ground_rect,
    make_albedo,
    make_alpha,
    make_emissive,
    make_ground_albedo,
    make_normal,
    make_orm,
    morph_delta_accessor,
    quat_from_direction,
    skinned_column,
    uv_sphere,
    write_glb,
)

SEED = 20261026
BLOCK_HALF = 30.0
PLAZA_HALF = 13.0
TOWER_RING = 22.0
TOWER_COUNT = 12
LAMP_COUNT = 28
PUNCTUAL_SLOTS = 8
# Sampling regions: the plaza north of the site compound (the crate depot), and
# the serviced ring between the pavement line and the block edge. The areas drive
# the lattice pitch in sample().
DEPOT_AREA = (2.0 * PLAZA_HALF) * (PLAZA_HALF + 5.5)
RING_INNER = 14.5
RING_OUTER = BLOCK_HALF - 0.8
RING_AREA = (2.0 * RING_OUTER) ** 2 - (2.0 * RING_INNER) ** 2
# The ring minus the tower footprints: what the street furniture can actually
# occupy.
RING_FREE = RING_AREA * 0.7


# ---------------------------------------------------------------------------
# Deterministic layout helpers
# ---------------------------------------------------------------------------


def jitter(index: int, salt: int) -> float:
    """Exact [-1, 1) from an integer hash; no libm, so platforms agree."""
    value = ((index + 1) * 2654435761) ^ ((salt + 1) * 40503) ^ SEED
    value &= 0xFFFFFF
    value = (value * 1103515245 + 12345) & 0xFFFFFFFF
    value = (value >> 8) & 0xFFFFFF
    return value / 8388608.0 * 2.0 - 1.0


def lattice(span: float, step: float) -> int:
    return max(1, int(2.0 * span / step))


def cell(index: int, salt: int, step: float, span: float) -> tuple[float, float]:
    """Wrapped lattice cell plus hash jitter, snapped to 0.001 m."""
    per_row = lattice(span, step)
    column = index % per_row
    row = (index // per_row) % per_row
    x = -span + (column + 0.5) * step + jitter(index, salt) * step * 0.32
    z = -span + (row + 0.5) * step + jitter(index, salt + 101) * step * 0.32
    return round(x, 3), round(z, 3)


def in_ring(x: float, z: float, inner: float, outer: float) -> bool:
    return (inner <= abs(x) <= outer and abs(z) <= outer) or (
        inner <= abs(z) <= outer and abs(x) <= outer
    )


def sample(
    total: int,
    salt: int,
    span: float,
    area: float,
    accept=None,
) -> list[tuple[float, float]]:
    """Jittered-lattice positions for `total` props spread over `area` square metres.

    The pitch follows from area/count, so a single pass holds about 60 % more
    cells than the props that need them and no two props land in the same cell.
    `accept` drops cells outside the region (the ring around the plaza); the
    probe ceiling keeps a mis-sized region from looping instead of under-filling.
    """
    step = min(span, math.sqrt(area / (1.6 * max(1, total))))
    limit = lattice(span, step) ** 2 * 4
    points: list[tuple[float, float]] = []
    index = 0
    while len(points) < total and index < limit:
        x, z = cell(index, salt, step, span)
        index += 1
        if accept is None or accept(x, z):
            points.append((x, z))
    if len(points) < total:
        # Under-filling means `area` was too small for the region the filter
        # actually admits; wrapping the lattice instead would stack props.
        raise ValueError(f"salt {salt}: sampled {len(points)} of {total} positions")
    return points


def add_yaw_chain(
    builder: GltfBuilder,
    name: str,
    position: tuple[float, float, float],
    yaw: float,
    meshes: list[int],
    coverage: tuple[float, ...],
) -> int:
    """A chain whose root is spun about Y; the levels stay identity.

    Import resolves `MSFT_lod.ids` as children of the root, so each level inherits
    the root transform and an extra rotation on the level would double the yaw:
    the prop would swing round when the selector dropped it, and the level's
    rotated AABB would widen the scene bounds away from the twin's.
    """
    root = add_lod_chain(builder, name, position, meshes, coverage)
    builder.nodes[root]["rotation"] = list(yaw_quat(yaw))
    return root


def yaw_quat(degrees: float) -> tuple[float, float, float, float]:
    half = math.radians(degrees) * 0.5
    return (0.0, math.sin(half), 0.0, math.cos(half))


def tilt_quat(degrees: float) -> tuple[float, float, float, float]:
    half = math.radians(degrees) * 0.5
    return (0.0, 0.0, math.sin(half), math.cos(half))


def scaled(base: int, density: float) -> int:
    return max(1, int(round(base * density)))


# ---------------------------------------------------------------------------
# Geometry
# ---------------------------------------------------------------------------

# Face order: outward normal, in-plane right vector, up vector. The bottom-left
# origin is derived from those three, and the grid triangles are emitted
# (a, a+1, b) / (b, a+1, b+1), which winds CCW when right x up == normal, so the
# table below keeps that identity on every side.
_BOX_SIDES = (
    ((0.0, 0.0, 1.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)),
    ((0.0, 0.0, -1.0), (-1.0, 0.0, 0.0), (0.0, 1.0, 0.0)),
    ((1.0, 0.0, 0.0), (0.0, 0.0, -1.0), (0.0, 1.0, 0.0)),
    ((-1.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0.0, 1.0, 0.0)),
)


def grid_box(hx: float, hy: float, hz: float, bays_u: int, bays_v: int, tile: float = 2.0):
    """Box whose four sides are bays_u x bays_v grids; the caps stay single quads.

    Each face owns its vertices so normals stay flat, and UVs run in tile units
    the way ground_rect() does, so one material serves every box in the scene.
    """
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    indices: list[int] = []

    for normal, right, up in _BOX_SIDES:
        width = 2.0 * (abs(right[0]) * hx + abs(right[2]) * hz)
        height = 2.0 * hy
        origin = (
            normal[0] * hx - right[0] * width * 0.5 - up[0] * height * 0.5,
            normal[1] * hy - right[1] * width * 0.5 - up[1] * height * 0.5,
            normal[2] * hz - right[2] * width * 0.5 - up[2] * height * 0.5,
        )
        base = len(positions)
        stride = bays_u + 1
        for row in range(bays_v + 1):
            for column in range(stride):
                u = column / bays_u
                v = row / bays_v
                positions.append(
                    (
                        origin[0] + right[0] * u * width + up[0] * v * height,
                        origin[1] + right[1] * u * width + up[1] * v * height,
                        origin[2] + right[2] * u * width + up[2] * v * height,
                    )
                )
                normals.append(normal)
                uvs.append((u * width / tile, (1.0 - v) * height / tile))
        for row in range(bays_v):
            for column in range(bays_u):
                a = base + row * stride + column
                b = a + stride
                indices.extend((a, a + 1, b, b, a + 1, b + 1))

    def cap(y: float, order: tuple[int, int, int, int], normal: tuple[float, float, float]):
        base = len(positions)
        for corner in order:
            sx, sz = ((-1, -1), (-1, 1), (1, 1), (1, -1))[corner]
            positions.append((sx * hx, y, sz * hz))
            normals.append(normal)
            uvs.append(((sx + 1) * 0.5, (sz + 1) * 0.5))
        indices.extend((base, base + 1, base + 2, base, base + 2, base + 3))

    cap(hy, (0, 1, 2, 3), (0.0, 1.0, 0.0))
    cap(-hy, (0, 3, 2, 1), (0.0, -1.0, 0.0))
    return positions, normals, uvs, indices


def cylinder(radius: float, height: float, segments: int, tile: float = 2.0):
    """Y-axis cylinder built from y = 0 upward, with n-gon caps."""
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    indices: list[int] = []

    for segment in range(segments):
        start = 2.0 * math.pi * segment / segments
        stop = 2.0 * math.pi * (segment + 1) / segments
        base = len(positions)
        for angle, ring in ((start, 0.0), (stop, 0.0), (start, height), (stop, height)):
            normal = (math.cos(angle), 0.0, math.sin(angle))
            positions.append((normal[0] * radius, ring, normal[2] * radius))
            normals.append(normal)
            uvs.append((angle / (2.0 * math.pi) * (2.0 * math.pi * radius / tile), ring / tile))
        indices.extend((base, base + 1, base + 2, base + 2, base + 1, base + 3))

    for ring, normal, reverse in ((0.0, (0.0, -1.0, 0.0), True), (height, (0.0, 1.0, 0.0), False)):
        center = len(positions)
        positions.append((0.0, ring, 0.0))
        normals.append(normal)
        uvs.append((0.5, 0.5))
        for segment in range(segments + 1):
            angle = 2.0 * math.pi * segment / segments
            positions.append((math.cos(angle) * radius, ring, math.sin(angle) * radius))
            normals.append(normal)
            uvs.append((0.5 + 0.5 * math.cos(angle), 0.5 + 0.5 * math.sin(angle)))
        for segment in range(segments):
            first = center + 1 + segment
            second = first + 1
            if reverse:
                indices.extend((center, first, second))
            else:
                indices.extend((center, second, first))
    return positions, normals, uvs, indices


def crossed_quads(size: float, base_y: float):
    """Three intersecting vertical quads: the cheap sign/foliage silhouette."""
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
                (direction[0] * du * size, base_y + dv * size, direction[2] * du * size)
            )
            normals.append(normal)
            uvs.append(((du + 1.0) * 0.5, 1.0 - dv))
        indices.extend((base, base + 1, base + 2, base, base + 2, base + 3))
    return positions, normals, uvs, indices


def flat_quad(size: float):
    """Ground-plane quad with a +Y normal, UVs in the same tile units as the road."""
    positions = [(-size, 0.0, -size), (-size, 0.0, size), (size, 0.0, size), (size, 0.0, -size)]
    normals = [(0.0, 1.0, 0.0)] * 4
    uvs = [(0.0, 0.0), (0.0, 1.0), (1.0, 1.0), (1.0, 0.0)]
    indices = [0, 1, 2, 0, 2, 3]
    return positions, normals, uvs, indices


# ---------------------------------------------------------------------------
# Scene stats, derived from the finished document
# ---------------------------------------------------------------------------


def document_stats(document: dict, binary: bytes) -> dict:
    """Census straight off the finished document, mirroring the loader's view.

    "triangles at LOD0" counts what the renderer would draw with every chain on
    its first level: untagged nodes plus chain roots, never the level nodes a
    chain lists in `MSFT_lod.ids`. That is the same set `--no-lod` and the twin
    file produce, so the asset stat and the `tris X of Y` HUD agree.
    """
    accessors = document["accessors"]

    def triangle_count(mesh_index: int) -> int:
        total = 0
        for primitive in document["meshes"][mesh_index]["primitives"]:
            total += accessors[primitive["indices"]]["count"] // 3
        return total

    level_nodes: set[int] = set()
    chain_roots = 0
    for node in document["nodes"]:
        extension = node.get("extensions", {}).get("MSFT_lod")
        if extension:
            chain_roots += 1
            level_nodes.update(extension["ids"])

    tagged_levels = 0
    nodes_with_mesh = 0
    triangles_at_lod0 = 0
    triangles_all_levels = 0
    for index, node in enumerate(document["nodes"]):
        if "mesh" not in node:
            continue
        nodes_with_mesh += 1
        if index in level_nodes:
            tagged_levels += 1
        else:
            triangles_at_lod0 += triangle_count(node["mesh"])
        triangles_all_levels += triangle_count(node["mesh"])
    tagged_levels += chain_roots
    return {
        "bytes": len(binary),
        "nodes": len(document["nodes"]),
        "drawn nodes": nodes_with_mesh,
        "meshes": len(document["meshes"]),
        "materials": len(document["materials"]),
        "images": len(document["images"]),
        "textures": len(document["textures"]),
        "chains": chain_roots,
        "tagged levels": tagged_levels,
        "triangles at LOD0": triangles_at_lod0,
        "triangles all levels": triangles_all_levels,
        "skins": len(document.get("skins", [])),
        "animations": len(document.get("animations", [])),
        "lights": len(document.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])),
    }


# ---------------------------------------------------------------------------
# Scene
# ---------------------------------------------------------------------------


def build_scale_scene(stem: str, density: float):
    builder = GltfBuilder()

    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)
    albedo_tex = builder.add_texture(builder.add_image(make_albedo(), f"{stem} albedo"), repeat)
    ground_tex = builder.add_texture(
        builder.add_image(make_ground_albedo(), f"{stem} ground"), repeat
    )
    mask_tex = builder.add_texture(builder.add_image(make_alpha(), f"{stem} alpha"), clamp)
    orm_tex = builder.add_texture(builder.add_image(make_orm(), f"{stem} orm"), repeat)
    normal_tex = builder.add_texture(builder.add_image(make_normal(), f"{stem} normal"), repeat)
    emissive_tex = builder.add_texture(
        builder.add_image(make_emissive(), f"{stem} emissive"), repeat
    )

    def material(
        label: str,
        *,
        texture: int | None = albedo_tex,
        color: tuple[float, float, float, float] = (0.8, 0.8, 0.8, 1.0),
        roughness: float = 0.65,
        metallic: float = 0.05,
        alpha_mode: str | None = None,
        double_sided: bool = False,
        normal_map: bool = False,
        occlusion: bool = False,
        glow: float | None = None,
    ) -> int:
        pbr: dict = {
            "baseColorFactor": list(color),
            "metallicFactor": metallic,
            "roughnessFactor": roughness,
        }
        if texture is not None:
            pbr["baseColorTexture"] = {"index": texture}
        definition: dict = {"name": label, "pbrMetallicRoughness": pbr}
        if normal_map:
            definition["normalTexture"] = {"index": normal_tex, "scale": 0.7}
        if occlusion:
            definition["occlusionTexture"] = {"index": orm_tex}
        if alpha_mode is not None:
            definition["alphaMode"] = alpha_mode
            if alpha_mode == "MASK":
                definition["alphaCutoff"] = 0.5
        if double_sided:
            definition["doubleSided"] = True
        if glow is not None:
            definition["emissiveFactor"] = [0.92, 0.8, 0.6]
            definition["extensions"] = {
                "KHR_materials_emissive_strength": {"emissiveStrength": glow}
            }
        return builder.add_material(definition)

    facade = material("Tower facade", color=(0.72, 0.7, 0.66, 1.0), roughness=0.78, occlusion=True)
    concrete = material("Concrete", color=(0.56, 0.56, 0.58, 1.0), roughness=0.9)
    asphalt = material("Asphalt", texture=ground_tex, color=(0.3, 0.31, 0.33, 1.0), roughness=0.95)
    paving = material("Plaza paving", texture=ground_tex, color=(0.68, 0.65, 0.6, 1.0), roughness=0.85)
    wood = material("Crate wood", color=(0.62, 0.44, 0.24, 1.0), roughness=0.72, normal_map=True)
    steel = material("Steel", color=(0.5, 0.55, 0.6, 1.0), metallic=0.85, roughness=0.38)
    paint = material("Safety paint", color=(0.85, 0.42, 0.08, 1.0), roughness=0.6)
    foliage = material(
        "Foliage",
        texture=mask_tex,
        color=(0.28, 0.55, 0.3, 1.0),
        roughness=0.8,
        alpha_mode="MASK",
        double_sided=True,
    )
    bark = material("Bark", color=(0.34, 0.26, 0.2, 1.0), roughness=0.9)
    glass = material(
        "Curtain glass",
        color=(0.4, 0.62, 0.8, 0.36),
        metallic=0.1,
        roughness=0.08,
        alpha_mode="BLEND",
        double_sided=True,
    )
    marking = material(
        "Road marking",
        texture=mask_tex,
        color=(0.92, 0.9, 0.85, 1.0),
        roughness=0.6,
        alpha_mode="MASK",
        double_sided=True,
    )
    lamp = material("Lamp head", texture=emissive_tex, glow=3.0, roughness=0.35)
    crane = material("Crane yellow", color=(0.86, 0.66, 0.1, 1.0), metallic=0.3, roughness=0.5)

    def chain_levels(label: str, geometries, mat: int) -> list[int]:
        return [
            builder.add_mesh(f"{label} LOD{level}", *geometry, mat)
            for level, geometry in enumerate(geometries)
        ]

    tower_heights = [9.0, 10.6, 12.2]
    tower_mesh_sets = [
        chain_levels(
            f"Tower{index}",
            [
                grid_box(3.2, height, 3.2, bays, floors)
                for bays, floors in ((48, 16), (12, 5), (4, 2))
            ],
            facade,
        )
        for index, height in enumerate(tower_heights)
    ]
    # The canopy carries the triangle budget the way a real one does: 5,120 at
    # LOD0 against 480 and 80 below, so the selector has something to save.
    tree_meshes = chain_levels(
        "Tree",
        [uv_sphere(1.5, segments=s, rings=r) for s, r in ((64, 40), (20, 12), (8, 5))],
        foliage,
    )
    crate_meshes = chain_levels(
        "Crate", [grid_box(0.4, 0.4, 0.4, n, n) for n in (8, 3, 1)], wood
    )
    container_meshes = chain_levels(
        "Container", [grid_box(3.0, 1.2, 1.2, n, m) for n, m in ((16, 4), (6, 2), (2, 1))], steel
    )

    pallet_mesh = builder.add_mesh("Pallet", *grid_box(0.6, 0.09, 0.4, 2, 1), wood)
    barrier_mesh = builder.add_mesh("Barrier", *grid_box(1.0, 0.5, 0.08, 2, 1), paint)
    kerb_mesh = builder.add_mesh("Kerb", *grid_box(0.5, 0.14, 0.24, 1, 1), concrete)
    bollard_mesh = builder.add_mesh("Bollard", *cylinder(0.09, 0.8, 8), steel)
    bin_mesh = builder.add_mesh("Waste bin", *cylinder(0.32, 0.9, 10), concrete)
    bench_mesh = builder.add_mesh("Bench", *grid_box(0.9, 0.22, 0.3, 2, 1), wood)
    planter_mesh = builder.add_mesh("Planter", *grid_box(0.45, 0.4, 0.45, 1, 1), concrete)
    cone_mesh = builder.add_mesh("Cone", *cylinder(0.18, 0.5, 8), paint)
    marking_mesh = builder.add_mesh("Road marking", *flat_quad(0.9), marking)
    sign_mesh = builder.add_mesh("Sign plate", *crossed_quads(0.7, 0.0), marking)
    glass_mesh = builder.add_mesh("Curtain panel", *grid_box(1.1, 1.4, 0.04, 1, 1), glass)
    pole_mesh = builder.add_mesh("Scaffold pole", *cylinder(0.05, 1.7, 6), steel)
    plank_mesh = builder.add_mesh("Scaffold plank", *grid_box(2.4, 0.06, 0.22, 2, 1), wood)
    trunk_mesh = builder.add_mesh("Tree trunk", *cylinder(0.18, 1.6, 8), bark)
    lamp_pole_mesh = builder.add_mesh("Lamp pole", *cylinder(0.09, 6.0, 8), steel)
    lamp_head_mesh = builder.add_mesh("Lamp head", *grid_box(0.28, 0.14, 0.2, 1, 1), lamp)
    door_mesh = builder.add_mesh("Hut panel", *grid_box(0.9, 1.1, 0.06, 1, 1), steel)
    slab_mesh = builder.add_mesh("Turntable slab", *grid_box(1.8, 0.2, 1.8, 2, 1), concrete)

    roots: list[int] = []
    for label, bounds in (
        ("Plaza", (-PLAZA_HALF, PLAZA_HALF, -PLAZA_HALF, PLAZA_HALF, 2.0)),
        ("Street north", (-BLOCK_HALF, BLOCK_HALF, 15.5, BLOCK_HALF, 2.0)),
        ("Street south", (-BLOCK_HALF, BLOCK_HALF, -BLOCK_HALF, -15.5, 2.0)),
        ("Street east", (15.5, BLOCK_HALF, -15.5, 15.5, 2.0)),
        ("Street west", (-BLOCK_HALF, -15.5, -15.5, 15.5, 2.0)),
    ):
        mesh = builder.add_mesh(label, *ground_rect(*bounds), paving if label == "Plaza" else asphalt)
        roots.append(builder.add_node(label, mesh=mesh))

    tower_positions = [
        (
            round(TOWER_RING * math.cos(2.0 * math.pi * index / TOWER_COUNT), 3),
            round(TOWER_RING * math.sin(2.0 * math.pi * index / TOWER_COUNT), 3),
        )
        for index in range(TOWER_COUNT)
    ]
    for index, (x, z) in enumerate(tower_positions):
        height = tower_heights[index % 3]
        roots.append(
            add_lod_chain(
                builder,
                f"tower{index:02d}",
                (x, height, z),
                tower_mesh_sets[index % 3],
                (0.2, 0.06, 0.015),
            )
        )

    def clear_of_towers(x: float, z: float, radius: float = 4.6) -> bool:
        """Props stay off the tower footprints (3.2 m half-extents, corner 4.53 m)."""
        return all(
            (x - tower_x) * (x - tower_x) + (z - tower_z) * (z - tower_z) > radius * radius
            for tower_x, tower_z in tower_positions
        )

    def street_ring(x: float, z: float) -> bool:
        return in_ring(x, z, RING_INNER, RING_OUTER) and clear_of_towers(x, z)

    def avoid(anchors: list[tuple[float, float]], radius: float):
        """Predicate: keep `radius` metres clear of every anchor position."""

        def check(x: float, z: float) -> bool:
            return all(
                (x - ax) * (x - ax) + (z - az) * (z - az) > radius * radius
                for ax, az in anchors
            )

        return check

    # The plaza's south strip is the site compound: turntable, hut panels and the
    # crane, so the crate lattice stays north of z = -5.5.
    def compound_free(x: float, z: float) -> bool:
        return z > -5.5

    # The depot stacks crates two and three high: a 0.8 m crate needs ~1.4 m of
    # pitch to sit clear, and the plaza only has room for 160 footprints. Each
    # crate keeps its own chain, so the tagged census is what it was.
    crate_total = scaled(400, density)
    stacks: list[int] = []
    remaining = crate_total
    while remaining:
        take = min(2 + len(stacks) % 2, remaining)
        stacks.append(take)
        remaining -= take
    crate = 0
    for spot, (x, z) in enumerate(
        sample(len(stacks), 7, PLAZA_HALF, DEPOT_AREA, compound_free)
    ):
        for tier in range(stacks[spot]):
            roots.append(
                add_yaw_chain(
                    builder,
                    f"crate{crate:03d}",
                    (x, round(0.8 * tier + 0.4, 3), z),
                    round(jitter(crate, 9) * 90.0, 2),
                    crate_meshes,
                    (0.06, 0.02, 0.006),
                )
            )
            crate += 1

    container_spots = sample(scaled(40, density), 23, RING_OUTER, RING_FREE, street_ring)
    for index, (x, z) in enumerate(container_spots):
        roots.append(
            add_yaw_chain(
                builder,
                f"container{index:02d}",
                (x, 1.2, z),
                round(jitter(index, 25) * 90.0, 2),
                container_meshes,
                (0.15, 0.05, 0.012),
            )
        )

    off_containers = avoid(container_spots, 3.6)

    def planted(x: float, z: float) -> bool:
        return street_ring(x, z) and off_containers(x, z)

    tree_spots = sample(scaled(90, density), 41, RING_OUTER, RING_FREE, planted)
    for index, (x, z) in enumerate(tree_spots):
        yaw = round(jitter(index, 43) * 180.0, 2)
        roots.append(
            add_yaw_chain(
                builder, f"tree{index:02d}", (x, 1.5, z), yaw, tree_meshes, (0.12, 0.04, 0.01)
            )
        )
        roots.append(builder.add_node(f"trunk{index:02d}", mesh=trunk_mesh, translation=(x, 0.0, z)))

    def place(
        label: str,
        mesh: int,
        total: int,
        salt: int,
        span: float,
        area: float,
        height: float,
        accept,
    ) -> None:
        for placed, (x, z) in enumerate(sample(total, salt, span, area, accept)):
            roots.append(
                builder.add_node(
                    f"{label}{placed:03d}",
                    mesh=mesh,
                    translation=(x, height, z),
                    rotation=yaw_quat(round(jitter(placed, salt + 7) * 180.0, 2)),
                )
            )

    # Street furniture with a footprint keeps clear of the planted anchors; the
    # flat or slim items (kerbs, bollards, road markings) only need the ring.
    off_anchors = avoid(container_spots + tree_spots, 1.3)

    def clear_ground(x: float, z: float) -> bool:
        return street_ring(x, z) and off_anchors(x, z)

    place("pallet", pallet_mesh, scaled(320, density), 11, RING_OUTER, RING_FREE, 0.09, clear_ground)
    place("planter", planter_mesh, scaled(64, density), 13, RING_OUTER, RING_FREE, 0.4, clear_ground)
    place("bench", bench_mesh, scaled(48, density), 17, RING_OUTER, RING_FREE, 0.22, clear_ground)
    place("barrier", barrier_mesh, scaled(400, density), 19, RING_OUTER, RING_FREE, 0.5, clear_ground)
    place("kerb", kerb_mesh, scaled(320, density), 29, RING_OUTER, RING_FREE, 0.14, street_ring)
    place("bollard", bollard_mesh, scaled(120, density), 31, RING_OUTER, RING_FREE, 0.0, street_ring)
    place("bin", bin_mesh, scaled(60, density), 37, RING_OUTER, RING_FREE, 0.0, clear_ground)
    place("cone", cone_mesh, scaled(150, density), 43, RING_OUTER, RING_FREE, 0.0, street_ring)
    place(
        "marking", marking_mesh, scaled(240, density), 47, RING_OUTER, RING_FREE, 0.02, street_ring
    )
    place("sign", sign_mesh, scaled(36, density), 53, RING_OUTER, RING_FREE, 1.6, clear_ground)

    for tower in range(scaled(TOWER_COUNT, density)):
        x, z = tower_positions[tower]
        for floor in range(4):
            for bay in range(2):
                roots.append(
                    builder.add_node(
                        f"glass{tower:02d}-{floor}-{bay}",
                        mesh=glass_mesh,
                        translation=(round(x - 1.1 + bay * 2.2, 3), round(2.6 + floor * 2.9, 3), round(z + 3.26, 3)),
                    )
                )

    for tower in range(scaled(4, density)):
        x, z = tower_positions[tower]
        for lift in range(10):
            for column in range(12):
                angle = 2.0 * math.pi * column / 12.0
                roots.append(
                    builder.add_node(
                        f"pole{tower}-{lift}-{column}",
                        mesh=pole_mesh,
                        translation=(round(x + 3.6 * math.cos(angle), 3), round(0.6 + lift * 1.7, 3), round(z + 3.6 * math.sin(angle), 3)),
                    )
                )
        for lift in range(4):
            for side in range(4):
                angle = math.radians(90.0 * side)
                roots.append(
                    builder.add_node(
                        f"plank{tower}-{lift}-{side}",
                        mesh=plank_mesh,
                        translation=(round(x + 3.4 * math.cos(angle), 3), round(1.4 + lift * 3.4, 3), round(z + 3.4 * math.sin(angle), 3)),
                        rotation=yaw_quat(90.0 * side),
                    )
                )

    lamp_heads: list[int] = []
    for index in range(LAMP_COUNT):
        angle = 2.0 * math.pi * index / LAMP_COUNT
        x = round((BLOCK_HALF - 2.0) * math.cos(angle), 3)
        z = round((BLOCK_HALF - 2.0) * math.sin(angle), 3)
        roots.append(builder.add_node(f"lamp pole{index:02d}", mesh=lamp_pole_mesh, translation=(x, 0.0, z)))
        head = builder.add_node(f"lamp head{index:02d}", mesh=lamp_head_mesh, translation=(x, 6.0, z))
        roots.append(head)
        lamp_heads.append(head)

    # One skinned mast and one morph payload, so the palette and delta paths are
    # exercised in a scene with thousands of other primitives.
    joint_heights = [0.0, 1.6, 3.2, 4.8]
    mast_x, mast_z = 8.0, -8.0
    mast_geometry = skinned_column(mast_x, 4.8, joint_heights, base_radius=0.3, segments=12, rings_per_joint=4)
    mast_mesh = builder.add_mesh(
        "Crane mast",
        mast_geometry[0],
        mast_geometry[1],
        mast_geometry[2],
        mast_geometry[3],
        crane,
        joint_sets=[mast_geometry[4]],
        weight_sets=[mast_geometry[5]],
    )
    joints = [builder.add_node("Crane root joint", translation=(mast_x, 0.0, mast_z))]
    for step in range(1, len(joint_heights)):
        builder.nodes[joints[-1]]["children"] = [len(builder.nodes)]
        joints.append(
            builder.add_node(
                f"Crane joint {step}",
                translation=(0.0, round(joint_heights[step] - joint_heights[step - 1], 3), 0.0),
            )
        )
    # Bind pose has to be the identity: the mesh is authored around
    # (mast_x, 0, 0) while the joint chain hangs at (mast_x, 0, mast_z), so the
    # inverse bind matrices undo both offsets.
    skin = builder.add_skin(
        joints,
        [
            [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, -mast_x, -height, -mast_z, 1.0]
            for height in joint_heights
        ],
    )
    # Only the root joint hangs from the scene: the loader rejects a node
    # referenced twice, and the remaining joints already chain from it.
    roots.append(joints[0])
    roots.append(builder.add_node("Crane mast node", mesh=mast_mesh, skin=skin))

    bag = uv_sphere(0.7, segments=16, rings=12)
    mesh_index = builder.add_mesh("Bulk bag", bag[0], bag[1], bag[2], bag[3], wood)
    # Both deltas keep the bag's underside above y = 0 even at weight 1, so no
    # animated pose sinks a prop through the pavement.
    builder.meshes[mesh_index]["primitives"][0]["targets"] = [
        {
            "POSITION": morph_delta_accessor(
                builder, [(p[0] * 0.45, p[1] * -0.3, p[2] * 0.45) for p in bag[0]]
            )
        },
        {
            "POSITION": morph_delta_accessor(
                builder,
                [(p[0] * 0.5, -(p[1] + 0.7) * 0.25, p[2] * 0.5) for p in bag[0]],
            )
        },
    ]
    builder.meshes[mesh_index]["weights"] = [0.0, 0.0]
    bags = [
        builder.add_node(
            f"bulk{index:02d}",
            mesh=mesh_index,
            translation=(x, 0.7, z),
            rotation=yaw_quat(round(jitter(index, 63) * 180.0, 2)),
        )
        for index, (x, z) in enumerate(
            sample(scaled(24, density), 61, RING_OUTER, RING_FREE, street_ring)
        )
    ]
    roots.extend(bags)

    hinges = [
        builder.add_node(
            f"Hut panel{index}",
            mesh=door_mesh,
            translation=(round(-11.6 + index * 7.2, 3), 1.1, -8.0),
        )
        for index in range(2)
    ]
    roots.extend(hinges)
    turntable = builder.add_node("Materials turntable", mesh=slab_mesh, translation=(-8.0, 0.2, -8.0))
    roots.append(turntable)

    times = [0.0, 1.0, 2.0, 3.0, 4.0]
    bag_weights = [(0.0, 0.0), (0.35, 0.05), (0.8, 0.2), (0.35, 0.05), (0.0, 0.0)]
    builder.add_animation(
        "site clip",
        [
            {
                "node": turntable,
                "path": "rotation",
                "times": times,
                "values": [yaw_quat(degree) for degree in (0.0, 90.0, 180.0, 270.0, 360.0)],
            },
            {
                "node": hinges[0],
                "path": "rotation",
                "times": times,
                "values": [yaw_quat(degree) for degree in (0.0, -35.0, -70.0, -35.0, 0.0)],
            },
            {
                "node": hinges[1],
                "path": "rotation",
                "times": times,
                "values": [yaw_quat(degree) for degree in (0.0, 25.0, 50.0, 25.0, 0.0)],
            },
            {
                "node": joints[1],
                "path": "rotation",
                "times": times,
                "values": [tilt_quat(degree) for degree in (0.0, 4.0, 10.0, 4.0, 0.0)],
            },
            {
                "node": joints[2],
                "path": "rotation",
                "times": times,
                "values": [tilt_quat(degree) for degree in (0.0, 5.0, 12.0, 5.0, 0.0)],
            },
            {
                "node": bags[0],
                "path": "weights",
                "times": times,
                "values": [weight for key in bag_weights for weight in key],
                "weight_targets": 2,
            },
        ],
    )

    sun_direction = (0.45, -1.0, 0.3)
    sun = builder.add_node("Key sun", rotation=quat_from_direction(sun_direction))
    roots.append(sun)
    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.96, 0.9], "intensity": 1.7}
    ]
    instances = [(0, sun, None, sun_direction)]
    for slot, head in enumerate(lamp_heads[:PUNCTUAL_SLOTS]):
        definitions.append(
            {
                "name": f"Street lamp {slot}",
                "type": "point",
                "color": [1.0, 0.72, 0.4],
                "intensity": 30.0,
                "range": 12.0,
            }
        )
        instances.append((slot + 1, head, None, None))
    add_punctual_lights(builder, definitions, instances)

    document = builder.document(roots, f"mr M3-10 scale benchmark ({stem})")
    document["extensionsUsed"] = [
        "MSFT_lod",
        "KHR_lights_punctual",
        "KHR_materials_emissive_strength",
    ]
    document["extensionsRequired"] = ["MSFT_lod", "KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    return document, bytes(builder.binary)


def write_pair(stem: str, document: dict, binary: bytes) -> dict:
    """Write the scene plus its MSFT_lod-free twin.

    The twin keeps every node index and keeps the light extensions: only the
    chain claims disappear, which is exactly the state `--no-lod` reproduces.
    """
    primary = MODEL_DIR / f"{stem}.glb"
    write_glb(document, binary, primary)

    twin = copy.deepcopy(document)
    twin["asset"]["generator"] = f"{document['asset']['generator']} (LOD0 twin)"
    for node in twin["nodes"]:
        node.pop("extras", None)
        extensions = node.get("extensions")
        if extensions is None:
            continue
        extensions.pop("MSFT_lod", None)
        if not extensions:
            node.pop("extensions", None)
    for key in ("extensionsUsed", "extensionsRequired"):
        twin[key] = [item for item in twin[key] if item != "MSFT_lod"]
    write_glb(twin, binary, MODEL_DIR / f"{stem}_lod0.glb")

    stats = document_stats(document, binary)
    stats["glb bytes"] = primary.stat().st_size
    stats["twin bytes"] = (MODEL_DIR / f"{stem}_lod0.glb").stat().st_size
    return stats


def main() -> int:
    for stem, density in (("scale_block", 1.0), ("scale_block_small", 0.25)):
        document, binary = build_scale_scene(stem, density)
        stats = write_pair(stem, document, binary)
        print(f"{stem}:")
        for key in (
            "bytes",
            "glb bytes",
            "twin bytes",
            "nodes",
            "drawn nodes",
            "meshes",
            "materials",
            "images",
            "textures",
            "chains",
            "tagged levels",
            "triangles at LOD0",
            "triangles all levels",
            "skins",
            "animations",
            "lights",
        ):
            print(f"  {key}: {stats[key]:,}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
