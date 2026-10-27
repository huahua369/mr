#!/usr/bin/env python3
"""Generate the cross-model texture-sharing fixtures for the asset registry.

    python tools/generate_registry_assets.py

`registry_shared_a.gltf` (sphere) and `registry_shared_b.gltf` (box) reference the
same two external PNGs, so the importer hands both models the same `sourceKey` per
image by design and the registry has to keep one GPU view per channel between them.
Geometry, names and material factors differ, which is what makes them two assets.
"""

from __future__ import annotations

import base64
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from generate_test_assets import (  # noqa: E402
    FIXTURE_DIR,
    ROOT,
    GltfBuilder,
    box,
    make_albedo,
    make_orm,
    uv_sphere,
)

GENERATOR = "mr registry fixture generator"
BASECOLOR = "registry_shared_basecolor.png"
ORM = "registry_shared_orm.png"


def add_uri_image(builder: GltfBuilder, uri: str, name: str) -> int:
    builder.images.append({"name": name, "uri": uri, "mimeType": "image/png"})
    return len(builder.images) - 1


def write_shared_images() -> None:
    for name, data in ((BASECOLOR, make_albedo()), (ORM, make_orm())):
        path = FIXTURE_DIR / name
        path.write_bytes(data)
        print(f"  {path.relative_to(ROOT.parent)}: {len(data)} bytes")


def write_gltf(builder: GltfBuilder, name: str, root_nodes: list[int]) -> None:
    document = builder.document(root_nodes, GENERATOR)
    payload = base64.b64encode(bytes(builder.binary)).decode("ascii")
    document["buffers"][0]["uri"] = "data:application/octet-stream;base64," + payload
    path = FIXTURE_DIR / name
    path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"  {path.relative_to(ROOT.parent)}: {path.stat().st_size} bytes")


def add_shared_material(builder: GltfBuilder, name: str, metallic: float, roughness: float) -> int:
    sampler = builder.add_sampler(repeat=True)
    basecolor = builder.add_texture(add_uri_image(builder, BASECOLOR, "shared basecolor"), sampler)
    orm = builder.add_texture(add_uri_image(builder, ORM, "shared ORM"), sampler)
    return builder.add_material({
        "name": name,
        "pbrMetallicRoughness": {
            "baseColorTexture": {"index": basecolor},
            "metallicRoughnessTexture": {"index": orm},
            "metallicFactor": metallic,
            "roughnessFactor": roughness,
        },
        "occlusionTexture": {"index": orm, "strength": 1.0},
    })


def build_fixtures() -> None:
    print("Registry fixtures:")
    write_shared_images()

    positions, normals, uvs, indices = uv_sphere(1.0, 32, 16)
    builder = GltfBuilder()
    material = add_shared_material(builder, "Registry sphere", 0.25, 0.4)
    mesh = builder.add_mesh("RegistrySphere", positions, normals, uvs, indices, material)
    node = builder.add_node("RegistrySphere", mesh=mesh, translation=(0.0, 1.0, 0.0))
    write_gltf(builder, "registry_shared_a.gltf", [node])

    positions, normals, uvs, indices = box(0.7)
    builder = GltfBuilder()
    material = add_shared_material(builder, "Registry cube", 0.9, 0.2)
    mesh = builder.add_mesh("RegistryCube", positions, normals, uvs, indices, material)
    node = builder.add_node("RegistryCube", mesh=mesh, translation=(0.0, 0.7, 0.0))
    write_gltf(builder, "registry_shared_b.gltf", [node])


def main() -> None:
    FIXTURE_DIR.mkdir(parents=True, exist_ok=True)
    build_fixtures()


if __name__ == "__main__":
    main()
