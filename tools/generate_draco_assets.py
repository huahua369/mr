#!/usr/bin/env python3
"""Generate the Draco fixtures and the draco_showcase twin assets.

Requires mr_draco_encode (built with the project). Run after a build:

    python tools/generate_draco_assets.py [--encoder out/build/x64-debug/bin/mr_draco_encode.exe]

The encoder quantizes nothing, so the decoded floats are bit-identical to the
arrays the uncompressed twin writes.
"""

from __future__ import annotations

import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from generate_test_assets import (  # noqa: E402
    COMPONENT_FLOAT,
    COMPONENT_UINT16,
    COMPONENT_UINT32,
    FIXTURE_DIR,
    MODEL_DIR,
    ROOT,
    GltfBuilder,
    box,
    ground_plane,
    uv_sphere,
    write_glb,
)

DRACO_EXTENSION = "KHR_draco_mesh_compression"
ATTRIBUTE_IDS = {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}


def resolve_encoder(explicit: str | None) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_file():
            raise SystemExit(f"encoder not found: {path}")
        return path
    for candidate in sorted((ROOT / "out" / "build").glob("x64-*/bin/mr_draco_encode.exe")):
        return candidate
    raise SystemExit("mr_draco_encode.exe not found; pass --encoder or build the project first")


class Encoder:
    def __init__(self, executable: Path, directory: Path) -> None:
        self.executable = executable
        self.directory = directory
        self.counter = 0

    def encode(
        self,
        name: str,
        positions: list[tuple[float, float, float]],
        normals: list[tuple[float, float, float]],
        uvs: list[tuple[float, float]],
        indices: list[int],
    ) -> bytes:
        self.counter += 1
        inputs = {
            "positions": b"".join(struct.pack("<3f", *p) for p in positions),
            "normals": b"".join(struct.pack("<3f", *n) for n in normals),
            "uvs": b"".join(struct.pack("<2f", *uv) for uv in uvs),
            "indices": b"".join(struct.pack("<I", index) for index in indices),
        }
        paths = {}
        for key, data in inputs.items():
            path = self.directory / f"{self.counter}-{name}.{key}.bin"
            path.write_bytes(data)
            paths[key] = path
        output = self.directory / f"{self.counter}-{name}.drc"
        command = [
            str(self.executable),
            "--positions", str(paths["positions"]),
            "--normals", str(paths["normals"]),
            "--uvs", str(paths["uvs"]),
            "--indices", str(paths["indices"]),
            "--vertices", str(len(positions)),
            "--output", str(output),
        ]
        subprocess.run(command, check=True)
        data = output.read_bytes()
        for path in paths.values():
            path.unlink()
        output.unlink()
        print(f"  {name}.drc: {len(data)} bytes for {len(positions)} vertices / "
              f"{len(indices) // 3} triangles")
        return data


def add_showcase_materials(builder: GltfBuilder) -> tuple[int, int, int]:
    sphere = builder.add_material({
        "name": "Draco sphere",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.85, 0.32, 0.18, 1.0],
            "metallicFactor": 0.15,
            "roughnessFactor": 0.35,
        },
    })
    cube = builder.add_material({
        "name": "Draco cube",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.2, 0.5, 0.9, 1.0],
            "metallicFactor": 0.9,
            "roughnessFactor": 0.18,
        },
    })
    ground = builder.add_material({
        "name": "Draco ground",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.35, 0.33, 0.3, 1.0],
            "metallicFactor": 0.0,
            "roughnessFactor": 0.85,
        },
    })
    return sphere, cube, ground


def add_draco_accessor(
    builder: GltfBuilder,
    component_type: int,
    count: int,
    type_name: str,
    *,
    minimum: list[float] | None = None,
    maximum: list[float] | None = None,
) -> int:
    accessor: dict = {
        "componentType": component_type,
        "count": count,
        "type": type_name,
    }
    if minimum is not None:
        accessor["min"] = minimum
    if maximum is not None:
        accessor["max"] = maximum
    builder.accessors.append(accessor)
    return len(builder.accessors) - 1


def add_draco_mesh(
    builder: GltfBuilder,
    name: str,
    draco: bytes,
    positions: list[tuple[float, float, float]],
    normals: list[tuple[float, float, float]],
    uvs: list[tuple[float, float]],
    indices: list[int],
    material: int,
) -> int:
    view = builder.add_view(draco)
    minimum = [min(p[i] for p in positions) for i in range(3)]
    maximum = [max(p[i] for p in positions) for i in range(3)]
    attributes = {
        "POSITION": add_draco_accessor(
            builder, COMPONENT_FLOAT, len(positions), "VEC3",
            minimum=minimum, maximum=maximum),
        "NORMAL": add_draco_accessor(
            builder, COMPONENT_FLOAT, len(normals), "VEC3"),
        "TEXCOORD_0": add_draco_accessor(
            builder, COMPONENT_FLOAT, len(uvs), "VEC2"),
    }
    component_type = COMPONENT_UINT16 if max(indices) < 65536 else COMPONENT_UINT32
    index_accessor = add_draco_accessor(
        builder, component_type, len(indices), "SCALAR")
    primitive = {
        "attributes": attributes,
        "indices": index_accessor,
        "material": material,
        "mode": 4,
        "extensions": {
            DRACO_EXTENSION: {
                "bufferView": view,
                "attributes": dict(ATTRIBUTE_IDS),
            }
        },
    }
    builder.meshes.append({"name": name, "primitives": [primitive]})
    return len(builder.meshes) - 1


def finish_document(builder: GltfBuilder, root_nodes: list[int], *, required: bool = False) -> dict:
    document = builder.document(root_nodes, "mr Draco fixture generator")
    document["extensionsUsed"] = [DRACO_EXTENSION]
    if required:
        document["extensionsRequired"] = [DRACO_EXTENSION]
    return document


def build_showcase(encoder: Encoder) -> None:
    print("Draco showcase:")
    sphere = uv_sphere(1.0, 192, 96)
    cube = box(0.5)
    ground = ground_plane(4.0, 4.0)

    draco_sphere = encoder.encode("showcase_sphere", *sphere)
    draco_cube = encoder.encode("showcase_cube", *cube)
    draco_ground = encoder.encode("showcase_ground", *ground)

    for compress in (True, False):
        builder = GltfBuilder()
        sphere_material, cube_material, ground_material = add_showcase_materials(builder)
        if compress:
            sphere_mesh = add_draco_mesh(
                builder, "DracoSphere", draco_sphere, *sphere, sphere_material)
            cube_mesh = add_draco_mesh(
                builder, "DracoCube", draco_cube, *cube, cube_material)
            ground_mesh = add_draco_mesh(
                builder, "DracoGround", draco_ground, *ground, ground_material)
        else:
            sphere_mesh = builder.add_mesh(
                "DracoSphere", *sphere, sphere_material)
            cube_mesh = builder.add_mesh(
                "DracoCube", *cube, cube_material)
            ground_mesh = builder.add_mesh(
                "DracoGround", *ground, ground_material)
        nodes = [
            builder.add_node("DracoSphere", mesh=sphere_mesh, translation=(0.0, 1.0, 0.0)),
            builder.add_node("DracoSphereShared", mesh=sphere_mesh,
                             translation=(-2.2, 0.5, 0.0), scale=(0.5, 0.5, 0.5)),
            builder.add_node("DracoCube", mesh=cube_mesh, translation=(2.2, 0.5, 0.0)),
            builder.add_node("DracoGround", mesh=ground_mesh),
        ]
        document = builder.document(nodes, "mr Draco showcase generator")
        if compress:
            document["extensionsUsed"] = [DRACO_EXTENSION]
        path = MODEL_DIR / ("draco_showcase.glb" if compress else "draco_showcase_raw.glb")
        write_glb(document, bytes(builder.binary), path)
        print(f"  {path.relative_to(ROOT.parent)}")


def build_fixtures(encoder: Encoder) -> None:
    print("Draco fixtures:")
    positions = [
        (-0.35, -0.3, 0.0),
        (0.4, -0.25, 0.0),
        (0.0, 0.4, 0.0),
    ]
    normals = [(0.0, 0.0, 1.0)] * 3
    uvs = [(0.0, 0.0), (1.0, 0.0), (0.5, 1.0)]
    indices = [0, 1, 2]
    draco = encoder.encode("triangle", positions, normals, uvs, indices)

    def write(name: str, mutate, *, required: bool = False) -> None:
        builder = GltfBuilder()
        material = builder.add_material({
            "name": "Draco triangle",
            "pbrMetallicRoughness": {"baseColorFactor": [0.8, 0.8, 0.8, 1.0]},
        })
        mesh = add_draco_mesh(builder, "Triangle", draco, positions, normals,
                              uvs, indices, material)
        node = builder.add_node("Triangle", mesh=mesh)
        document = finish_document(builder, [node], required=required)
        mutate(builder, document)
        document["buffers"][0]["byteLength"] = len(builder.binary)
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    write("draco_triangle.glb", lambda builder, document: None, required=True)
    write("draco_corrupt.glb",
          lambda builder, document: builder.buffer_views[0].update(
              {"byteLength": max(8, document["bufferViews"][0]["byteLength"] // 3)}))
    build_bad_buffer_view(write)
    build_missing_attribute(write)
    build_non_triangle(write)
    build_morph(write)


def build_bad_buffer_view(write) -> None:
    def mutate(builder: GltfBuilder, document: dict) -> None:
        primitive = document["meshes"][0]["primitives"][0]
        primitive["extensions"][DRACO_EXTENSION]["bufferView"] = 99
    write("draco_bad_buffer_view.glb", mutate)


def build_missing_attribute(write) -> None:
    def mutate(builder: GltfBuilder, document: dict) -> None:
        primitive = document["meshes"][0]["primitives"][0]
        del primitive["extensions"][DRACO_EXTENSION]["attributes"]["TEXCOORD_0"]
    write("draco_missing_attribute.glb", mutate)


def build_non_triangle(write) -> None:
    def mutate(builder: GltfBuilder, document: dict) -> None:
        document["meshes"][0]["primitives"][0]["mode"] = 0
    write("draco_non_triangle.glb", mutate)


def build_morph(write) -> None:
    def mutate(builder: GltfBuilder, document: dict) -> None:
        view = builder.add_view(b"".join(struct.pack("<3f", 0.0, 0.1, 0.0) for _ in range(3)))
        target = builder.add_accessor(view, COMPONENT_FLOAT, 3, "VEC3")
        document["meshes"][0]["primitives"][0]["targets"] = [{"POSITION": target}]
    write("draco_morph.glb", mutate)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--encoder", help="path to mr_draco_encode.exe")
    args = parser.parse_args()

    FIXTURE_DIR.mkdir(parents=True, exist_ok=True)
    MODEL_DIR.mkdir(parents=True, exist_ok=True)
    encoder_path = resolve_encoder(args.encoder)
    print(f"encoder: {encoder_path}")
    with tempfile.TemporaryDirectory(prefix="mr-draco-") as directory:
        encoder = Encoder(encoder_path, Path(directory))
        build_showcase(encoder)
        build_fixtures(encoder)


if __name__ == "__main__":
    main()
