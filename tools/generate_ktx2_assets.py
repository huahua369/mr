#!/usr/bin/env python3
"""Generate the KTX2/BasisU fixtures and the ktx2_showcase assets.

Requires mr_ktx2_encode (built with the project) and Pillow. Run after a build:

    python tools/generate_ktx2_assets.py [--encoder out/build/x64-debug/bin/mr_ktx2_encode.exe]
"""

from __future__ import annotations

import argparse
import base64
import io
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from generate_test_assets import (  # noqa: E402
    FIXTURE_DIR,
    MODEL_DIR,
    ROOT,
    GltfBuilder,
    box,
    ground_plane,
    uv_sphere,
    write_glb,
)

# ---------------------------------------------------------------------------
# Source images (RGBA8)
# ---------------------------------------------------------------------------


def make_albedo(size: int = 64) -> Image.Image:
    image = Image.new("RGBA", (size, size))
    pixels = image.load()
    for y in range(size):
        for x in range(size):
            checker = ((x // 8) + (y // 8)) % 2
            ring = int(96.0 + 96.0 * math.sin(math.hypot(x - size / 2, y - size / 2) * 0.55))
            pixels[x, y] = (
                ring,
                64 + checker * 120,
                220 - ring // 2,
                255,
            )
    return image


def make_normal(size: int = 64) -> Image.Image:
    image = Image.new("RGBA", (size, size))
    pixels = image.load()
    for y in range(size):
        for x in range(size):
            nx = 0.38 * math.sin(2.0 * math.pi * x / 16.0)
            ny = 0.38 * math.cos(2.0 * math.pi * y / 16.0)
            nz = math.sqrt(max(0.0, 1.0 - nx * nx - ny * ny))
            pixels[x, y] = (
                round((nx * 0.5 + 0.5) * 255),
                round((ny * 0.5 + 0.5) * 255),
                round((nz * 0.5 + 0.5) * 255),
                255,
            )
    return image


def make_orm(size: int = 32) -> Image.Image:
    image = Image.new("RGBA", (size, size))
    pixels = image.load()
    for y in range(size):
        for x in range(size):
            occlusion = 255 if (x + y) % 16 < 12 else 176
            roughness = 56 + ((x * 13 + y * 7) % 5) * 36
            metallic = 255 if (x // 8 + y // 8) % 2 else 12
            pixels[x, y] = (occlusion, roughness, metallic, 255)
    return image


def make_emissive(size: int = 32) -> Image.Image:
    image = Image.new("RGBA", (size, size))
    pixels = image.load()
    for y in range(size):
        for x in range(size):
            glow = 255 if ((x // 4) + (y // 4)) % 2 else 72
            pixels[x, y] = (glow, glow // 2, 255 - glow // 3, 255)
    return image


def make_twin(size: int = 16) -> Image.Image:
    image = Image.new("RGBA", (size, size))
    pixels = image.load()
    for y in range(size):
        for x in range(size):
            pixels[x, y] = ((x * 17) % 256, (y * 17) % 256, 128, 255)
    return image


def png_bytes(image: Image.Image) -> bytes:
    buffer = io.BytesIO()
    image.save(buffer, format="PNG")
    return buffer.getvalue()


def rgba_bytes(image: Image.Image) -> bytes:
    return image.convert("RGBA").tobytes()


# ---------------------------------------------------------------------------
# Encoder wrapper
# ---------------------------------------------------------------------------


def resolve_encoder(explicit: str | None) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_file():
            raise SystemExit(f"encoder not found: {path}")
        return path
    for candidate in sorted((ROOT / "out" / "build").glob("x64-*/bin/mr_ktx2_encode.exe")):
        return candidate
    raise SystemExit("mr_ktx2_encode.exe not found; pass --encoder or build the project first")


class Encoder:
    def __init__(self, executable: Path, directory: Path) -> None:
        self.executable = executable
        self.directory = directory
        self.counter = 0

    def encode(
        self,
        image: Image.Image,
        name: str,
        fmt: str = "rgba8",
        *,
        srgb: bool = False,
        mips: bool = True,
        normal: bool = False,
    ) -> bytes:
        self.counter += 1
        raw_path = self.directory / f"source-{self.counter}.rgba"
        out_path = self.directory / f"{name}.ktx2"
        raw_path.write_bytes(rgba_bytes(image))
        command = [
            str(self.executable),
            "--input", str(raw_path),
            "--width", str(image.width),
            "--height", str(image.height),
            "--output", str(out_path),
            "--format", fmt,
        ]
        if srgb:
            command.append("--srgb")
        if not mips:
            command.append("--no-mips")
        if normal:
            command.append("--normal")
        subprocess.run(command, check=True)
        data = out_path.read_bytes()
        raw_path.unlink()
        out_path.unlink()
        print(f"  {name}.ktx2: {len(data)} bytes ({fmt}{', srgb' if srgb else ''}"
              f"{', no mips' if not mips else ''}{', normal' if normal else ''})")
        return data


# ---------------------------------------------------------------------------
# glTF helpers
# ---------------------------------------------------------------------------


def add_buffer_image(builder: GltfBuilder, data: bytes, name: str, mime: str) -> int:
    view = builder.add_view(data)
    builder.images.append({"name": name, "bufferView": view, "mimeType": mime})
    return len(builder.images) - 1


def add_uri_image(builder: GltfBuilder, uri: str, name: str, mime: str) -> int:
    builder.images.append({"name": name, "uri": uri, "mimeType": mime})
    return len(builder.images) - 1


def png_uri(image: Image.Image) -> str:
    payload = base64.b64encode(png_bytes(image)).decode("ascii")
    return "data:image/png;base64," + payload


def add_basisu_texture(
    builder: GltfBuilder,
    sampler: int,
    core_source: int | None,
    basisu_source: int,
) -> int:
    texture: dict = {"sampler": sampler, "extensions": {
        "KHR_texture_basisu": {"source": basisu_source}
    }}
    if core_source is not None:
        texture["source"] = core_source
    builder.textures.append(texture)
    return len(builder.textures) - 1


def add_box_node(builder: GltfBuilder, material: int, name: str = "Quad") -> int:
    positions, normals, uvs, indices = box(1.0)
    mesh = builder.add_mesh(name, positions, normals, uvs, indices, material)
    return builder.add_node(name, mesh=mesh)


def write_gltf(builder: GltfBuilder, path: Path) -> None:
    document = builder.document([0], "mr KTX2 fixture generator")
    document["extensionsUsed"] = ["KHR_texture_basisu"]
    payload = base64.b64encode(bytes(builder.binary)).decode("ascii")
    document["buffers"][0]["uri"] = "data:application/octet-stream;base64," + payload
    path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n")
    print(f"  {path.relative_to(ROOT.parent)}")


# ---------------------------------------------------------------------------
# Fixtures
# ---------------------------------------------------------------------------


def build_fixtures(encoder: Encoder) -> None:
    print("KTX2 fixtures:")
    albedo = make_albedo()
    orm = make_orm()
    twin = make_twin()

    ktx2_uastc = encoder.encode(albedo, "ktx2_uastc", "uastc", srgb=True)
    ktx2_etc1s = encoder.encode(orm, "ktx2_etc1s", "etc1s", mips=True)
    ktx2_rgba8 = encoder.encode(twin, "ktx2_rgba8", "rgba8", srgb=True)
    ktx2_missing = encoder.encode(albedo, "ktx2_missing_mips", "uastc", srgb=True, mips=False)
    ktx2_unsupported = encoder.encode(orm, "ktx2_unsupported", "r8", mips=False)

    (FIXTURE_DIR / "ktx2_uastc.ktx2").write_bytes(ktx2_uastc)
    (FIXTURE_DIR / "ktx2_etc1s.ktx2").write_bytes(ktx2_etc1s)
    (FIXTURE_DIR / "ktx2_rgba8.ktx2").write_bytes(ktx2_rgba8)
    (FIXTURE_DIR / "ktx2_missing_mips.ktx2").write_bytes(ktx2_missing)
    (FIXTURE_DIR / "ktx2_unsupported.ktx2").write_bytes(ktx2_unsupported)
    (FIXTURE_DIR / "ktx2_core_fallback.ktx2").write_bytes(ktx2_unsupported)
    (FIXTURE_DIR / "ktx2_bad_magic.ktx2").write_bytes(b"NOTKTX2DATA" + bytes(52))

    # UASTC sRGB base colour with a PNG fallback on the texture.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=True)
    ktx2_image = add_uri_image(builder, "ktx2_uastc.ktx2", "albedo ktx2", "image/ktx2")
    png_image = add_uri_image(builder, png_uri(albedo), "albedo png", "image/png")
    texture = add_basisu_texture(builder, sampler, png_image, ktx2_image)
    material = builder.add_material({
        "name": "UASTC base colour",
        "pbrMetallicRoughness": {"baseColorTexture": {"index": texture}},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_uastc.gltf")

    # ETC1S metallic-roughness/occlusion (linear slots) with a PNG fallback.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=True)
    ktx2_image = add_uri_image(builder, "ktx2_etc1s.ktx2", "orm ktx2", "image/ktx2")
    png_image = add_uri_image(builder, png_uri(orm), "orm png", "image/png")
    texture = add_basisu_texture(builder, sampler, png_image, ktx2_image)
    material = builder.add_material({
        "name": "ETC1S ORM",
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.8, 0.75, 0.7, 1.0],
            "metallicRoughnessTexture": {"index": texture},
            "metallicFactor": 1.0,
            "roughnessFactor": 1.0,
        },
        "occlusionTexture": {"index": texture},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_etc1s.gltf")

    # Native RGBA8 KTX2: pixels are copied verbatim, no fallback needed.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=False)
    ktx2_image = add_uri_image(builder, "ktx2_rgba8.ktx2", "twin ktx2", "image/ktx2")
    texture = builder.add_texture(ktx2_image, sampler)
    material = builder.add_material({
        "name": "RGBA8 KTX2",
        "pbrMetallicRoughness": {"baseColorTexture": {"index": texture}},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_rgba8.gltf")

    # UASTC with only level 0: the loader must fall back to RGBA8 + its mip chain.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=True)
    ktx2_image = add_uri_image(builder, "ktx2_missing_mips.ktx2", "incomplete ktx2", "image/ktx2")
    texture = builder.add_texture(ktx2_image, sampler)
    material = builder.add_material({
        "name": "Incomplete BasisU",
        "pbrMetallicRoughness": {"baseColorTexture": {"index": texture}},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_missing_mips.gltf")

    # Corrupt container: the KTX2 path must report the failure, not feed stb.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=True)
    ktx2_image = add_uri_image(builder, "ktx2_bad_magic.ktx2", "bad magic", "image/ktx2")
    texture = builder.add_texture(ktx2_image, sampler)
    material = builder.add_material({
        "name": "Bad KTX2",
        "pbrMetallicRoughness": {"baseColorTexture": {"index": texture}},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_bad_magic.gltf")

    # Valid container, unsupported pixel format.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=True)
    ktx2_image = add_uri_image(builder, "ktx2_unsupported.ktx2", "r8", "image/ktx2")
    texture = builder.add_texture(ktx2_image, sampler)
    material = builder.add_material({
        "name": "Unsupported KTX2",
        "pbrMetallicRoughness": {"baseColorTexture": {"index": texture}},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_unsupported.gltf")

    # Unusable BasisU source with a valid core PNG: must fall back and load.
    builder = GltfBuilder()
    sampler = builder.add_sampler(repeat=True)
    ktx2_image = add_uri_image(builder, "ktx2_core_fallback.ktx2", "r8", "image/ktx2")
    png_image = add_uri_image(builder, png_uri(albedo), "fallback png", "image/png")
    texture = add_basisu_texture(builder, sampler, png_image, ktx2_image)
    material = builder.add_material({
        "name": "Core fallback",
        "pbrMetallicRoughness": {"baseColorTexture": {"index": texture}},
    })
    add_box_node(builder, material)
    write_gltf(builder, FIXTURE_DIR / "ktx2_core_fallback.gltf")


# ---------------------------------------------------------------------------
# Showcase
# ---------------------------------------------------------------------------


def build_showcase(encoder: Encoder) -> None:
    print("KTX2 showcase:")
    albedo = make_albedo()
    normal = make_normal()
    orm = make_orm()
    emissive = make_emissive()
    twin = make_twin()

    albedo_ktx2 = encoder.encode(albedo, "showcase_albedo", "uastc", srgb=True)
    normal_ktx2 = encoder.encode(normal, "showcase_normal", "uastc", normal=True)
    orm_ktx2 = encoder.encode(orm, "showcase_orm", "etc1s")
    emissive_ktx2 = encoder.encode(emissive, "showcase_emissive", "etc1s", srgb=True)
    twin_ktx2 = encoder.encode(twin, "showcase_twin", "rgba8", srgb=True)

    for variant, twin_uses_ktx2 in (("ktx2_showcase", True), ("ktx2_showcase_png", False)):
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)

        albedo_k = add_buffer_image(builder, albedo_ktx2, "albedo ktx2", "image/ktx2")
        albedo_p = add_buffer_image(builder, png_bytes(albedo), "albedo png", "image/png")
        normal_k = add_buffer_image(builder, normal_ktx2, "normal ktx2", "image/ktx2")
        normal_p = add_buffer_image(builder, png_bytes(normal), "normal png", "image/png")
        orm_k = add_buffer_image(builder, orm_ktx2, "orm ktx2", "image/ktx2")
        orm_p = add_buffer_image(builder, png_bytes(orm), "orm png", "image/png")
        emissive_k = add_buffer_image(builder, emissive_ktx2, "emissive ktx2", "image/ktx2")
        emissive_p = add_buffer_image(builder, png_bytes(emissive), "emissive png", "image/png")
        twin_k = add_buffer_image(builder, twin_ktx2, "twin ktx2", "image/ktx2")
        twin_p = add_buffer_image(builder, png_bytes(twin), "twin png", "image/png")

        base_texture = add_basisu_texture(builder, repeat, albedo_p, albedo_k)
        normal_texture = add_basisu_texture(builder, repeat, normal_p, normal_k)
        orm_texture = add_basisu_texture(builder, repeat, orm_p, orm_k)
        emissive_texture = add_basisu_texture(builder, repeat, emissive_p, emissive_k)
        if twin_uses_ktx2:
            twin_texture = add_basisu_texture(builder, repeat, twin_p, twin_k)
        else:
            twin_texture = builder.add_texture(twin_p, repeat)

        base_material = builder.add_material({
            "name": "UASTC base colour",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": base_texture},
                "metallicFactor": 0.15,
                "roughnessFactor": 0.35,
            },
        })
        normal_material = builder.add_material({
            "name": "UASTC normal",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.62, 0.66, 0.72, 1.0],
                "metallicFactor": 0.35,
                "roughnessFactor": 0.22,
            },
            "normalTexture": {"index": normal_texture, "scale": 1.0},
        })
        orm_material = builder.add_material({
            "name": "ETC1S ORM",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.85, 0.8, 0.72, 1.0],
                "metallicRoughnessTexture": {"index": orm_texture},
                "metallicFactor": 1.0,
                "roughnessFactor": 1.0,
            },
            "occlusionTexture": {"index": orm_texture, "strength": 1.0},
        })
        emissive_material = builder.add_material({
            "name": "ETC1S emissive",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.03, 0.03, 0.04, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.55,
            },
            "emissiveFactor": [1.0, 0.9, 0.8],
            "emissiveTexture": {"index": emissive_texture},
        })
        twin_material = builder.add_material({
            "name": "RGBA8 KTX2 twin",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": twin_texture},
                "metallicFactor": 0.1,
                "roughnessFactor": 0.5,
            },
        })

        sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(0.9)
        materials = [
            ("UASTC base colour node", base_material, -4.4),
            ("UASTC normal node", normal_material, -2.2),
            ("ETC1S ORM node", orm_material, 0.0),
            ("ETC1S emissive node", emissive_material, 2.2),
            ("RGBA8 KTX2 twin node", twin_material, 4.4),
        ]
        roots: list[int] = []
        for name, material, x in materials:
            mesh = builder.add_mesh(name, sphere_positions, sphere_normals, sphere_uvs,
                                    sphere_indices, material)
            roots.append(builder.add_node(name, mesh=mesh, translation=(x, 1.0, 0.0)))

        ground_material = builder.add_material({
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.2, 0.21, 0.23, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        })
        ground_positions, ground_normals, ground_uvs, ground_indices = ground_plane(7.0, 1.0)
        ground_mesh = builder.add_mesh("Ground", ground_positions, ground_normals,
                                       ground_uvs, ground_indices, ground_material)
        roots.append(builder.add_node("Ground node", mesh=ground_mesh))

        document = builder.document(roots, "mr KTX2 showcase")
        document["extensionsUsed"] = ["KHR_texture_basisu"]
        write_glb(document, bytes(builder.binary), MODEL_DIR / f"{variant}.glb")
        print(f"  {variant}.glb")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--encoder", help="path to mr_ktx2_encode.exe")
    arguments = parser.parse_args()

    encoder_path = resolve_encoder(arguments.encoder)
    print(f"encoder: {encoder_path}")
    FIXTURE_DIR.mkdir(parents=True, exist_ok=True)
    MODEL_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mr-ktx2-") as directory:
        encoder = Encoder(encoder_path, Path(directory))
        build_fixtures(encoder)
        build_showcase(encoder)
    print("Generated KTX2 fixtures and showcase assets")


if __name__ == "__main__":
    main()
