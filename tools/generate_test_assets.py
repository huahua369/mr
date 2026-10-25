#!/usr/bin/env python3
"""Generate the small, license-free glTF assets used by mr tests and the default scene."""

from __future__ import annotations

import base64
import json
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
MODEL_DIR = ROOT / "assets" / "models"
FIXTURE_DIR = ROOT / "tests" / "fixtures"

COMPONENT_FLOAT = 5126
COMPONENT_UINT8 = 5121
COMPONENT_UINT16 = 5123
COMPONENT_UINT32 = 5125
TARGET_ARRAY_BUFFER = 34962
TARGET_ELEMENT_ARRAY_BUFFER = 34963


class GltfBuilder:
    def __init__(self) -> None:
        self.binary = bytearray()
        self.accessors: list[dict] = []
        self.buffer_views: list[dict] = []
        self.meshes: list[dict] = []
        self.nodes: list[dict] = []
        self.materials: list[dict] = []
        self.images: list[dict] = []
        self.textures: list[dict] = []
        self.samplers: list[dict] = []
        self.scenes: list[dict] = []
        self.document_extensions: dict = {}

    def add_view(self, data: bytes, target: int | None = None, byte_stride: int | None = None) -> int:
        while len(self.binary) % 4:
            self.binary.append(0)
        view: dict = {
            "buffer": 0,
            "byteOffset": len(self.binary),
            "byteLength": len(data),
        }
        if target is not None:
            view["target"] = target
        if byte_stride is not None:
            view["byteStride"] = byte_stride
        self.binary.extend(data)
        self.buffer_views.append(view)
        return len(self.buffer_views) - 1

    def add_accessor(
        self,
        view: int,
        component_type: int,
        count: int,
        type_name: str,
        *,
        byte_offset: int = 0,
        normalized: bool = False,
        minimum: list[float] | None = None,
        maximum: list[float] | None = None,
    ) -> int:
        accessor: dict = {
            "bufferView": view,
            "byteOffset": byte_offset,
            "componentType": component_type,
            "count": count,
            "type": type_name,
        }
        if normalized:
            accessor["normalized"] = True
        if minimum is not None:
            accessor["min"] = minimum
        if maximum is not None:
            accessor["max"] = maximum
        self.accessors.append(accessor)
        return len(self.accessors) - 1

    def add_image(self, png: bytes, name: str, mime: str = "image/png") -> int:
        view = self.add_view(png)
        self.images.append({"name": name, "bufferView": view, "mimeType": mime})
        return len(self.images) - 1

    def add_sampler(self, *, repeat: bool = True) -> int:
        wrap = 10497 if repeat else 33071
        self.samplers.append(
            {
                "magFilter": 9729,
                "minFilter": 9987,
                "wrapS": wrap,
                "wrapT": wrap,
            }
        )
        return len(self.samplers) - 1

    def add_texture(self, image: int, sampler: int) -> int:
        self.textures.append({"sampler": sampler, "source": image})
        return len(self.textures) - 1

    def add_material(self, material: dict) -> int:
        self.materials.append(material)
        return len(self.materials) - 1

    def add_mesh(
        self,
        name: str,
        positions: list[tuple[float, float, float]],
        normals: list[tuple[float, float, float]] | None,
        uvs: list[tuple[float, float]] | None,
        indices: list[int],
        material: int,
        tangents: list[tuple[float, float, float, float]] | None = None,
    ) -> int:
        position_bytes = b"".join(struct.pack("<3f", *p) for p in positions)
        position_view = self.add_view(position_bytes, TARGET_ARRAY_BUFFER)
        minimum = [min(p[i] for p in positions) for i in range(3)]
        maximum = [max(p[i] for p in positions) for i in range(3)]
        attributes = {
            "POSITION": self.add_accessor(
                position_view,
                COMPONENT_FLOAT,
                len(positions),
                "VEC3",
                minimum=minimum,
                maximum=maximum,
            )
        }

        if normals is not None:
            normal_bytes = b"".join(struct.pack("<3f", *n) for n in normals)
            normal_view = self.add_view(normal_bytes, TARGET_ARRAY_BUFFER)
            attributes["NORMAL"] = self.add_accessor(
                normal_view, COMPONENT_FLOAT, len(normals), "VEC3"
            )
        if uvs is not None:
            uv_bytes = b"".join(struct.pack("<2f", *uv) for uv in uvs)
            uv_view = self.add_view(uv_bytes, TARGET_ARRAY_BUFFER)
            attributes["TEXCOORD_0"] = self.add_accessor(
                uv_view, COMPONENT_FLOAT, len(uvs), "VEC2"
            )
        if tangents is not None:
            tangent_bytes = b"".join(struct.pack("<4f", *t) for t in tangents)
            tangent_view = self.add_view(tangent_bytes, TARGET_ARRAY_BUFFER)
            attributes["TANGENT"] = self.add_accessor(
                tangent_view, COMPONENT_FLOAT, len(tangents), "VEC4"
            )

        if max(indices) < 65536:
            index_bytes = b"".join(struct.pack("<H", i) for i in indices)
            component_type = COMPONENT_UINT16
        else:
            index_bytes = b"".join(struct.pack("<I", i) for i in indices)
            component_type = COMPONENT_UINT32
        index_view = self.add_view(index_bytes, TARGET_ELEMENT_ARRAY_BUFFER)
        index_accessor = self.add_accessor(
            index_view, component_type, len(indices), "SCALAR"
        )

        primitive = {
            "attributes": attributes,
            "indices": index_accessor,
            "material": material,
            "mode": 4,
        }
        self.meshes.append({"name": name, "primitives": [primitive]})
        return len(self.meshes) - 1

    def add_node(
        self,
        name: str,
        *,
        mesh: int | None = None,
        translation: tuple[float, float, float] | None = None,
        rotation: tuple[float, float, float, float] | None = None,
        scale: tuple[float, float, float] | None = None,
        children: list[int] | None = None,
    ) -> int:
        node: dict = {"name": name}
        if mesh is not None:
            node["mesh"] = mesh
        if translation is not None:
            node["translation"] = list(translation)
        if rotation is not None:
            node["rotation"] = list(rotation)
        if scale is not None:
            node["scale"] = list(scale)
        if children:
            node["children"] = children
        self.nodes.append(node)
        return len(self.nodes) - 1

    def document(self, root_nodes: list[int], generator: str) -> dict:
        self.scenes.append({"name": "Scene", "nodes": root_nodes})
        return {
            "asset": {"version": "2.0", "generator": generator},
            "scene": 0,
            "scenes": self.scenes,
            "nodes": self.nodes,
            "meshes": self.meshes,
            "materials": self.materials,
            "textures": self.textures,
            "images": self.images,
            "samplers": self.samplers,
            "accessors": self.accessors,
            "bufferViews": self.buffer_views,
            "buffers": [{"byteLength": len(self.binary)}],
        }


def write_glb(document: dict, binary: bytes, path: Path) -> None:
    json_chunk = json.dumps(document, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    json_chunk += b" " * ((4 - len(json_chunk) % 4) % 4)
    binary_chunk = binary + b"\x00" * ((4 - len(binary) % 4) % 4)
    total = 12 + 8 + len(json_chunk) + 8 + len(binary_chunk)
    payload = struct.pack("<4sII", b"glTF", 2, total)
    payload += struct.pack("<I4s", len(json_chunk), b"JSON") + json_chunk
    payload += struct.pack("<I4s", len(binary_chunk), b"BIN\x00") + binary_chunk
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)


def uv_sphere(radius: float, segments: int = 48, rings: int = 24):
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    for ring in range(rings + 1):
        theta = math.pi * ring / rings
        sin_theta = math.sin(theta)
        cos_theta = math.cos(theta)
        for segment in range(segments + 1):
            phi = 2.0 * math.pi * segment / segments
            direction = (
                sin_theta * math.cos(phi),
                cos_theta,
                sin_theta * math.sin(phi),
            )
            positions.append(tuple(component * radius for component in direction))
            normals.append(direction)
            uvs.append((segment / segments, ring / rings))

    indices: list[int] = []
    stride = segments + 1
    for ring in range(rings):
        for segment in range(segments):
            a = ring * stride + segment
            d = a + 1
            b = a + stride
            c = b + 1
            indices.extend((a, d, b, b, d, c))
    return positions, normals, uvs, indices


def uv_sphere_tangents(
    segments: int = 48,
    rings: int = 24,
    transform: dict | None = None,
):
    """Per-vertex tangents matching uv_sphere(), optionally with the same
    KHR_texture_transform normal-frame correction scene_shade.slang applies."""

    def dot(a, b):
        return sum(x * y for x, y in zip(a, b))

    def cross(a, b):
        return (
            a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0],
        )

    def normalize(v):
        length = math.sqrt(dot(v, v))
        return tuple(c / length for c in v)

    matrix = None
    if transform is not None:
        scale_x, scale_y = transform.get("scale", [1.0, 1.0])
        rotation = transform.get("rotation", 0.0)
        m00 = math.cos(rotation) * scale_x
        m01 = -math.sin(rotation) * scale_y
        m10 = math.sin(rotation) * scale_x
        m11 = math.cos(rotation) * scale_y
        matrix = (m00, m01, m10, m11, m00 * m11 - m01 * m10)

    tangents = []
    for ring in range(rings + 1):
        theta = math.pi * ring / rings
        sin_theta = math.sin(theta)
        cos_theta = math.cos(theta)
        for segment in range(segments + 1):
            phi = 2.0 * math.pi * segment / segments
            normal = (
                sin_theta * math.cos(phi),
                cos_theta,
                sin_theta * math.sin(phi),
            )
            tangent = (-math.sin(phi), 0.0, math.cos(phi))
            bitangent = cross(normal, tangent)
            if matrix is not None:
                m00, m01, m10, m11, determinant = matrix
                corrected_tangent = tuple(
                    (m11 * t - m10 * b) / determinant
                    for t, b in zip(tangent, bitangent)
                )
                corrected_bitangent = tuple(
                    (-m01 * t + m00 * b) / determinant
                    for t, b in zip(tangent, bitangent)
                )
                tangent = normalize(
                    tuple(
                        c - n * dot(normal, corrected_tangent)
                        for c, n in zip(corrected_tangent, normal)
                    )
                )
                bitangent = normalize(
                    tuple(
                        c - n * dot(normal, corrected_bitangent)
                        for c, n in zip(corrected_bitangent, normal)
                    )
                )
                bitangent = normalize(
                    tuple(
                        c - t * dot(tangent, bitangent)
                        for c, t in zip(bitangent, tangent)
                    )
                )
            sign = 1.0 if dot(cross(normal, tangent), bitangent) >= 0.0 else -1.0
            tangents.append((tangent[0], tangent[1], tangent[2], sign))
    return tangents


def box(half_size: float):
    faces = [
        ((0.0, 0.0, 1.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)),
        ((0.0, 0.0, -1.0), (-1.0, 0.0, 0.0), (0.0, 1.0, 0.0)),
        ((1.0, 0.0, 0.0), (0.0, 0.0, -1.0), (0.0, 1.0, 0.0)),
        ((-1.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0.0, 1.0, 0.0)),
        ((0.0, 1.0, 0.0), (1.0, 0.0, 0.0), (0.0, 0.0, -1.0)),
        ((0.0, -1.0, 0.0), (1.0, 0.0, 0.0), (0.0, 0.0, 1.0)),
    ]
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    indices: list[int] = []
    for normal, tangent, bitangent in faces:
        base = len(positions)
        for tu, tv in ((-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)):
            positions.append(
                (
                    (normal[0] + tangent[0] * tu + bitangent[0] * tv) * half_size,
                    (normal[1] + tangent[1] * tu + bitangent[1] * tv) * half_size,
                    (normal[2] + tangent[2] * tu + bitangent[2] * tv) * half_size,
                )
            )
            normals.append(normal)
            uvs.append(((tu + 1.0) * 0.5, (1.0 - tv) * 0.5))
        indices.extend((base, base + 1, base + 2, base, base + 2, base + 3))
    return positions, normals, uvs, indices


def ground_plane(size: float, tiles: float):
    positions = [
        (-size, 0.0, -size),
        (-size, 0.0, size),
        (size, 0.0, size),
        (size, 0.0, -size),
    ]
    normals = [(0.0, 1.0, 0.0)] * 4
    uvs = [(0.0, 0.0), (0.0, tiles), (tiles, tiles), (tiles, 0.0)]
    indices = [0, 1, 2, 0, 2, 3]
    return positions, normals, uvs, indices


def vertical_quad(half_width: float, height: float):
    positions = [
        (-half_width, 0.0, 0.0),
        (half_width, 0.0, 0.0),
        (half_width, height, 0.0),
        (-half_width, height, 0.0),
    ]
    normals = [(0.0, 0.0, 1.0)] * 4
    uvs = [(0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)]
    indices = [0, 1, 2, 0, 2, 3]
    return positions, normals, uvs, indices


def quat_from_direction(direction: tuple[float, float, float]):
    """Rotation whose local -Z axis points along `direction` (glTF light aim)."""
    length = math.sqrt(sum(component * component for component in direction))
    forward = tuple(component / length for component in direction)
    up_hint = (0.0, 1.0, 0.0) if abs(forward[1]) < 0.99 else (0.0, 0.0, 1.0)
    right = (
        forward[1] * up_hint[2] - forward[2] * up_hint[1],
        forward[2] * up_hint[0] - forward[0] * up_hint[2],
        forward[0] * up_hint[1] - forward[1] * up_hint[0],
    )
    right_length = math.sqrt(sum(component * component for component in right))
    right = tuple(component / right_length for component in right)
    # right x forward completes a right-handed basis whose third column is
    # -forward, matching the glTF convention that a light aims down local -Z.
    up = (
        right[1] * forward[2] - right[2] * forward[1],
        right[2] * forward[0] - right[0] * forward[2],
        right[0] * forward[1] - right[1] * forward[0],
    )
    # Columns are (right, up, -forward); convert the matrix to a quaternion.
    m00, m01, m02 = right[0], up[0], -forward[0]
    m10, m11, m12 = right[1], up[1], -forward[1]
    m20, m21, m22 = right[2], up[2], -forward[2]
    trace = m00 + m11 + m22
    if trace > 0.0:
        scale = math.sqrt(trace + 1.0) * 2.0
        w = 0.25 * scale
        x = (m21 - m12) / scale
        y = (m02 - m20) / scale
        z = (m10 - m01) / scale
    elif m00 > m11 and m00 > m22:
        scale = math.sqrt(1.0 + m00 - m11 - m22) * 2.0
        w = (m21 - m12) / scale
        x = 0.25 * scale
        y = (m01 + m10) / scale
        z = (m02 + m20) / scale
    elif m11 > m22:
        scale = math.sqrt(1.0 + m11 - m00 - m22) * 2.0
        w = (m02 - m20) / scale
        x = (m01 + m10) / scale
        y = 0.25 * scale
        z = (m12 + m21) / scale
    else:
        scale = math.sqrt(1.0 + m22 - m00 - m11) * 2.0
        w = (m10 - m01) / scale
        x = (m02 + m20) / scale
        y = (m12 + m21) / scale
        z = 0.25 * scale
    length = math.sqrt(x * x + y * y + z * z + w * w)
    return (x / length, y / length, z / length, w / length)


def translate_geometry(geometry, offset):
    positions, normals, uvs, indices = geometry
    moved = [
        (p[0] + offset[0], p[1] + offset[1], p[2] + offset[2]) for p in positions
    ]
    return moved, normals, uvs, indices


def join_geometries(geometries):
    """Concatenate geometries into one primitive, remapping each index range.

    M2-06 needs self-intersecting transparency inside a single draw: per-object
    sorting cannot fix that case, so the meshes have to be fused here rather
    than placed on sibling nodes.
    """
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    indices: list[int] = []
    for geometry in geometries:
        part_positions, part_normals, part_uvs, part_indices = geometry
        base = len(positions)
        positions.extend(part_positions)
        normals.extend(part_normals)
        uvs.extend(part_uvs)
        indices.extend(index + base for index in part_indices)
    return positions, normals, uvs, indices


def make_albedo() -> bytes:
    image = Image.new("RGB", (256, 256), (42, 48, 58))
    draw = ImageDraw.Draw(image)
    palette = [
        (204, 120, 72),
        (88, 138, 150),
        (214, 192, 142),
        (96, 112, 128),
        (178, 86, 82),
        (120, 154, 104),
    ]
    for ty in range(8):
        for tx in range(8):
            color = palette[(tx * 3 + ty * 5 + (tx ^ ty)) % len(palette)]
            if (tx + ty) % 4 == 0:
                color = tuple(min(255, c + 24) for c in color)
            x0 = tx * 32
            y0 = ty * 32
            draw.rectangle((x0, y0, x0 + 31, y0 + 31), fill=color)
            draw.rectangle((x0, y0, x0 + 31, y0 + 31), outline=(24, 28, 34), width=2)
            if (tx * 7 + ty * 3) % 5 == 0:
                draw.ellipse((x0 + 7, y0 + 7, x0 + 25, y0 + 25), fill=(236, 226, 208))
    for i in range(0, 256, 16):
        draw.line((i, 0, 255 - i, 255), fill=(255, 255, 255, 40), width=1)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_ground_albedo() -> bytes:
    image = Image.new("RGB", (256, 256), (72, 76, 84))
    draw = ImageDraw.Draw(image)
    cell = 64
    for ty in range(4):
        for tx in range(4):
            shade = 86 + ((tx + ty) % 2) * 8 + ((tx * 5 + ty * 3) % 4) * 3
            x0 = tx * cell
            y0 = ty * cell
            draw.rectangle(
                (x0, y0, x0 + cell - 1, y0 + cell - 1),
                fill=(shade + 4, shade + 7, shade + 12),
            )
            draw.rectangle(
                (x0, y0, x0 + cell - 1, y0 + cell - 1),
                outline=(48, 51, 57),
                width=2,
            )
            draw.rectangle(
                (x0 + 8, y0 + 8, x0 + cell - 9, y0 + cell - 9),
                outline=(shade + 18, shade + 21, shade + 26),
                width=1,
            )
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_orm() -> bytes:
    image = Image.new("RGB", (256, 256))
    pixels = image.load()
    for y in range(256):
        for x in range(256):
            tile_x = x // 32
            tile_y = y // 32
            border = min(x % 32, 31 - (x % 32), y % 32, 31 - (y % 32))
            ao = 1.0 if border > 3 else 0.55
            roughness = 0.18 + 0.7 * (((tile_x * 5 + tile_y * 3) % 7) / 6.0)
            metallic = 0.92 if (tile_x * 2 + tile_y) % 3 == 0 else 0.08
            pixels[x, y] = (
                int(ao * 255),
                int(roughness * 255),
                int(metallic * 255),
            )
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_normal() -> bytes:
    image = Image.new("RGB", (256, 256))
    pixels = image.load()
    frequency = 4.0

    def height(u: float, v: float) -> float:
        return (
            0.45 * math.sin(2.0 * math.pi * frequency * u) *
            math.sin(2.0 * math.pi * frequency * v)
            + 0.25 * math.cos(2.0 * math.pi * frequency * 2.0 * (u + v))
        )

    step = 1.0 / 256.0
    strength = 1.8
    for y in range(256):
        for x in range(256):
            u = x / 256.0
            v = y / 256.0
            dx = (height(u + step, v) - height(u - step, v)) / (2.0 * step)
            dy = (height(u, v + step) - height(u, v - step)) / (2.0 * step)
            nx = -dx * strength
            ny = -dy * strength
            nz = 1.0
            length = math.sqrt(nx * nx + ny * ny + nz * nz)
            pixels[x, y] = (
                int((nx / length * 0.5 + 0.5) * 255),
                int((ny / length * 0.5 + 0.5) * 255),
                int((nz / length * 0.5 + 0.5) * 255),
            )
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_alpha() -> bytes:
    image = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    draw.ellipse((24, 24, 232, 232), fill=(232, 142, 58, 255))
    draw.ellipse((64, 64, 192, 192), fill=(250, 235, 208, 255))
    draw.ellipse((100, 100, 156, 156), fill=(60, 128, 140, 255))
    for angle in range(0, 360, 30):
        radians = math.radians(angle)
        x = 128 + math.cos(radians) * 104
        y = 128 + math.sin(radians) * 104
        draw.ellipse((x - 10, y - 10, x + 10, y + 10), fill=(40, 44, 52, 255))
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_emissive() -> bytes:
    image = Image.new("RGB", (128, 128), (10, 6, 4))
    draw = ImageDraw.Draw(image)
    for i in range(0, 128, 16):
        intensity = 120 + (i * 7) % 135
        draw.rectangle((i, 0, i + 7, 127), fill=(intensity, int(intensity * 0.45), int(intensity * 0.12)))
        draw.rectangle((0, i, 127, i + 7), fill=(intensity, int(intensity * 0.45), int(intensity * 0.12)))
    draw.ellipse((32, 32, 96, 96), fill=(255, 220, 150))
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_material_checker() -> bytes:
    """Small RGBA checker for material-extension fixtures."""
    image = Image.new("RGBA", (32, 32), (28, 32, 40, 255))
    draw = ImageDraw.Draw(image)
    palette = [(212, 136, 78, 255), (86, 142, 158, 255), (206, 194, 150, 255), (150, 92, 104, 255)]
    for ty in range(4):
        for tx in range(4):
            x0 = tx * 8
            y0 = ty * 8
            draw.rectangle((x0, y0, x0 + 7, y0 + 7), fill=palette[(tx + ty * 3) % 4])
    draw.rectangle((0, 0, 31, 31), outline=(20, 24, 30, 255), width=2)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def transform_uvs(uvs, transform: dict):
    """Bake KHR_texture_transform into UVs for the equivalence assets."""
    offset = transform.get("offset", [0.0, 0.0])
    scale = transform.get("scale", [1.0, 1.0])
    rotation = transform.get("rotation", 0.0)
    cosine = math.cos(rotation)
    sine = math.sin(rotation)
    baked = []
    for u, v in uvs:
        x = scale[0] * u
        y = scale[1] * v
        baked.append(
            (offset[0] + cosine * x - sine * y, offset[1] + sine * x + cosine * y)
        )
    return baked


def material_texture_info(
    texture: int,
    transform: dict | None = None,
    tex_coord: int | None = None,
) -> dict:
    info: dict = {"index": texture}
    if transform is not None or tex_coord is not None:
        extension: dict = dict(transform or {})
        if tex_coord is not None:
            extension["texCoord"] = tex_coord
        info["extensions"] = {"KHR_texture_transform": extension}
    return info


def build_pbr_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)

    albedo_image = builder.add_image(make_albedo(), "albedo")
    normal_image = builder.add_image(make_normal(), "normal")
    orm_image = builder.add_image(make_orm(), "orm")
    alpha_image = builder.add_image(make_alpha(), "alpha")
    emissive_image = builder.add_image(make_emissive(), "emissive")
    ground_image = builder.add_image(make_ground_albedo(), "ground albedo")

    albedo_texture = builder.add_texture(albedo_image, repeat)
    normal_texture = builder.add_texture(normal_image, repeat)
    orm_texture = builder.add_texture(orm_image, repeat)
    alpha_texture = builder.add_texture(alpha_image, clamp)
    emissive_texture = builder.add_texture(emissive_image, clamp)
    ground_texture = builder.add_texture(ground_image, repeat)

    gold = builder.add_material(
        {
            "name": "Gold",
            "pbrMetallicRoughness": {
                "baseColorFactor": [1.0, 0.71, 0.29, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.16,
            },
        }
    )
    rough_metal = builder.add_material(
        {
            "name": "Rough metal",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.62, 0.63, 0.66, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.62,
            },
        }
    )
    matte = builder.add_material(
        {
            "name": "Matte red",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.66, 0.08, 0.06, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.85,
            },
        }
    )
    textured = builder.add_material(
        {
            "name": "Textured PBR",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": albedo_texture},
                "metallicRoughnessTexture": {"index": orm_texture},
                "metallicFactor": 1.0,
                "roughnessFactor": 1.0,
            },
            "normalTexture": {"index": normal_texture, "scale": 0.5},
            "occlusionTexture": {"index": orm_texture, "strength": 1.0},
        }
    )
    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": ground_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.82,
            },
        }
    )
    alpha_blend = builder.add_material(
        {
            "name": "Blend glass",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.34, 0.62, 0.88, 0.45],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.12,
            },
            "alphaMode": "BLEND",
            "doubleSided": True,
        }
    )
    alpha_mask = builder.add_material(
        {
            "name": "Alpha mask",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": alpha_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "alphaMode": "MASK",
            "alphaCutoff": 0.5,
        }
    )
    double_sided = builder.add_material(
        {
            "name": "Double sided",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.14, 0.58, 0.52, 1.0],
                "metallicFactor": 0.1,
                "roughnessFactor": 0.42,
            },
            "doubleSided": True,
        }
    )
    emissive_material = builder.add_material(
        {
            "name": "Emissive",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.08, 0.05, 0.03, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.5,
            },
            "emissiveFactor": [1.0, 0.5, 0.2],
            "emissiveTexture": {"index": emissive_texture},
        }
    )
    mirror = builder.add_material(
        {
            "name": "Mirrored",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.18, 0.42, 0.82, 1.0],
                "metallicFactor": 0.35,
                "roughnessFactor": 0.22,
            },
        }
    )

    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(1.0)
    sphere_meshes = [
        builder.add_mesh("Gold sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, gold),
        builder.add_mesh("Rough sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, rough_metal),
        builder.add_mesh("Matte sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, matte),
    ]

    cube_positions, cube_normals, cube_uvs, cube_indices = box(0.7)
    textured_cube = builder.add_mesh(
        "Textured cube", cube_positions, cube_normals, cube_uvs, cube_indices, textured
    )
    emissive_cube = builder.add_mesh(
        "Emissive cube", cube_positions[:24], cube_normals, cube_uvs, cube_indices, emissive_material
    )
    mirrored_cube = builder.add_mesh(
        "Mirrored cube", cube_positions, cube_normals, cube_uvs, cube_indices, mirror
    )

    ground_positions, ground_normals, ground_uvs, ground_indices = ground_plane(5.5, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, ground_uvs, ground_indices, ground
    )
    quad_positions, quad_normals, quad_uvs, quad_indices = vertical_quad(0.85, 2.0)
    alpha_quad = builder.add_mesh(
        "Alpha quad", quad_positions, quad_normals, quad_uvs, quad_indices, alpha_mask
    )
    double_quad = builder.add_mesh(
        "Double sided quad", quad_positions, quad_normals, quad_uvs, quad_indices, double_sided
    )
    blend_quad = builder.add_mesh(
        "Blend quad", quad_positions, quad_normals, quad_uvs, quad_indices, alpha_blend
    )

    half_angle = math.radians(12.0)
    roots: list[int] = []

    roots.append(builder.add_node("Gold node", mesh=sphere_meshes[0], translation=(-3.2, 1.0, 0.0)))
    roots.append(builder.add_node("Rough node", mesh=sphere_meshes[1], translation=(0.0, 1.0, 0.0)))
    roots.append(builder.add_node("Matte node", mesh=sphere_meshes[2], translation=(3.2, 1.0, 0.0)))
    roots.append(builder.add_node("Ground node", mesh=ground_mesh))

    parent = builder.add_node(
        "Textured parent",
        translation=(-1.9, 1.1, 3.3),
        rotation=(0.0, math.sin(half_angle), 0.0, math.cos(half_angle)),
        children=[],
    )
    child = builder.add_node("Textured child", mesh=textured_cube)
    builder.nodes[parent]["children"] = [child]
    roots.append(parent)

    roots.append(
        builder.add_node("Alpha node", mesh=alpha_quad, translation=(0.2, 0.15, 3.2))
    )
    roots.append(
        builder.add_node(
            "Double sided node",
            mesh=double_quad,
            translation=(4.8, 0.15, 2.8),
            rotation=(0.0, math.sin(math.radians(70.0)), 0.0, math.cos(math.radians(70.0))),
        )
    )
    roots.append(
        builder.add_node(
            "Blend node",
            mesh=blend_quad,
            translation=(5.0, 0.15, 4.2),
            rotation=(0.0, math.sin(math.radians(35.0)), 0.0, math.cos(math.radians(35.0))),
        )
    )
    roots.append(
        builder.add_node(
            "Emissive node",
            mesh=emissive_cube,
            translation=(2.8, 0.55, 2.6),
            scale=(0.55, 0.55, 0.55),
        )
    )
    roots.append(
        builder.add_node(
            "Mirrored node",
            mesh=mirrored_cube,
            translation=(-4.6, 0.7, 1.7),
            scale=(-0.7, 0.7, 0.7),
        )
    )

    document = builder.document(roots, "mr test asset generator")
    write_glb(document, bytes(builder.binary), MODEL_DIR / "pbr_showcase.glb")


def build_instance_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)

    albedo_texture = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    alpha_texture = builder.add_texture(builder.add_image(make_alpha(), "alpha"), clamp)
    ground_texture = builder.add_texture(
        builder.add_image(make_ground_albedo(), "ground albedo"), repeat
    )

    cube = builder.add_material(
        {
            "name": "Instanced cube",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": albedo_texture},
                "baseColorFactor": [0.9, 0.85, 0.75, 1.0],
                "metallicFactor": 0.15,
                "roughnessFactor": 0.55,
            },
        }
    )
    sphere = builder.add_material(
        {
            "name": "Instanced sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.2, 0.62, 0.66, 1.0],
                "metallicFactor": 0.9,
                "roughnessFactor": 0.3,
            },
        }
    )
    masked = builder.add_material(
        {
            "name": "Instanced mask",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": alpha_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "alphaMode": "MASK",
            "alphaCutoff": 0.5,
        }
    )
    two_sided = builder.add_material(
        {
            "name": "Instanced double sided",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.14, 0.58, 0.52, 1.0],
                "metallicFactor": 0.1,
                "roughnessFactor": 0.42,
            },
            "doubleSided": True,
        }
    )
    blended = builder.add_material(
        {
            "name": "Instanced blend",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.34, 0.62, 0.88, 0.4],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.12,
            },
            "alphaMode": "BLEND",
            "doubleSided": True,
        }
    )
    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": ground_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.82,
            },
        }
    )

    cube_positions, cube_normals, cube_uvs, cube_indices = box(0.42)
    cube_mesh = builder.add_mesh("Shared cube", cube_positions, cube_normals, cube_uvs, cube_indices, cube)

    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(0.4, segments=24, rings=12)
    sphere_mesh = builder.add_mesh(
        "Shared sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, sphere
    )

    quad_positions, quad_normals, quad_uvs, quad_indices = vertical_quad(0.5, 1.0)
    masked_mesh = builder.add_mesh(
        "Shared mask quad", quad_positions, quad_normals, quad_uvs, quad_indices, masked
    )
    two_sided_mesh = builder.add_mesh(
        "Shared double sided quad", quad_positions, quad_normals, quad_uvs, quad_indices, two_sided
    )
    blended_mesh = builder.add_mesh(
        "Shared blend quad", quad_positions, quad_normals, quad_uvs, quad_indices, blended
    )

    ground_positions, ground_normals, ground_uvs, ground_indices = ground_plane(6.0, 3.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, ground_uvs, ground_indices, ground
    )

    roots: list[int] = []
    roots.append(builder.add_node("Ground node", mesh=ground_mesh))

    # A 5x5 grid: one mesh and one material, 25 different transforms, so the
    # renderer must collapse the whole grid into a single instanced draw.
    for row in range(5):
        for column in range(5):
            angle = math.radians(18.0 * (row + column))
            size = 0.75 + 0.12 * ((row + column) % 3)
            roots.append(
                builder.add_node(
                    f"Cube {row}-{column}",
                    mesh=cube_mesh,
                    translation=(row - 2.0, 0.42 * size, column - 2.0),
                    rotation=(0.0, math.sin(angle / 2.0), 0.0, math.cos(angle / 2.0)),
                    scale=(size, size, size),
                )
            )

    # Mirrored transforms get their own index range, so this column must batch
    # apart from the grid above instead of silently disabling instancing.
    for index in range(3):
        roots.append(
            builder.add_node(
                f"Mirrored cube {index}",
                mesh=cube_mesh,
                translation=(-0.8 + index * 0.8, 0.42 * 0.9, -4.2),
                scale=(-0.9, 0.9, 0.9),
            )
        )

    for index in range(8):
        angle = 2.0 * math.pi * index / 8.0
        roots.append(
            builder.add_node(
                f"Sphere {index}",
                mesh=sphere_mesh,
                translation=(3.4 * math.cos(angle), 0.4, 3.4 * math.sin(angle)),
            )
        )

    for index in range(4):
        angle = math.radians(24.0 * index)
        roots.append(
            builder.add_node(
                f"Mask quad {index}",
                mesh=masked_mesh,
                translation=(-4.6 + index * 1.1, 0.05, 1.2),
                rotation=(0.0, math.sin(angle / 2.0), 0.0, math.cos(angle / 2.0)),
            )
        )

    for index in range(4):
        angle = math.radians(30.0 + 22.0 * index)
        roots.append(
            builder.add_node(
                f"Double sided quad {index}",
                mesh=two_sided_mesh,
                translation=(1.4 + index * 1.0, 0.05, -3.4),
                rotation=(0.0, math.sin(angle / 2.0), 0.0, math.cos(angle / 2.0)),
            )
        )

    # BLEND draws stay one-per-instance on purpose: merging would reorder them.
    for index in range(6):
        angle = math.radians(60.0 * index)
        roots.append(
            builder.add_node(
                f"Blend quad {index}",
                mesh=blended_mesh,
                translation=(1.8 * math.cos(angle), 0.05, 4.6 + 0.4 * math.sin(angle)),
                rotation=(0.0, math.sin(angle / 2.0), 0.0, math.cos(angle / 2.0)),
            )
        )

    document = builder.document(roots, "mr test asset generator")
    write_glb(document, bytes(builder.binary), MODEL_DIR / "instance_showcase.glb")


def build_transparency_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)

    albedo_texture = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    alpha_texture = builder.add_texture(builder.add_image(make_alpha(), "alpha"), clamp)
    ground_texture = builder.add_texture(
        builder.add_image(make_ground_albedo(), "ground albedo"), repeat
    )

    def blend_material(name: str, color: tuple[float, float, float, float], roughness: float) -> int:
        return builder.add_material(
            {
                "name": name,
                "pbrMetallicRoughness": {
                    "baseColorFactor": list(color),
                    "metallicFactor": 0.0,
                    "roughnessFactor": roughness,
                },
                "alphaMode": "BLEND",
                # Both faces carry alpha, so the accumulation path has to blend
                # them independently instead of trusting one draw order.
                "doubleSided": True,
            }
        )

    cube = builder.add_material(
        {
            "name": "Transparent fixture cube",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": albedo_texture},
                "baseColorFactor": [0.88, 0.86, 0.82, 1.0],
                "metallicFactor": 0.12,
                "roughnessFactor": 0.5,
            },
        }
    )
    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": ground_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.82,
            },
        }
    )
    masked = builder.add_material(
        {
            "name": "Mask card",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": alpha_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "alphaMode": "MASK",
            "alphaCutoff": 0.5,
        }
    )

    red_shell = blend_material("Intersecting red shell", (0.86, 0.24, 0.2, 0.34), 0.16)
    blue_shell = blend_material("Overlapping blue sphere", (0.2, 0.42, 0.9, 0.38), 0.14)
    amber_shell = blend_material("Overlapping amber sphere", (0.95, 0.66, 0.18, 0.38), 0.14)
    pane_materials = [
        blend_material(f"Stack pane {index}", (0.2 + 0.18 * index, 0.5, 0.9 - 0.16 * index, 0.26), 0.1)
        for index in range(5)
    ]
    curtain = blend_material("Shadow curtain", (0.55, 0.8, 0.95, 0.45), 0.22)

    cube_positions, cube_normals, cube_uvs, cube_indices = box(0.45)
    cube_mesh = builder.add_mesh("Cube", cube_positions, cube_normals, cube_uvs, cube_indices, cube)

    shell_geometry = uv_sphere(0.9, segments=32, rings=16)
    offset_shell = translate_geometry(shell_geometry, (0.62, 0.0, 0.0))
    # One primitive holding two interpenetrating surfaces: the triangle stream
    # crosses itself, so no object-level sort key can make this correct.
    fused_mesh = builder.add_mesh(
        "Intersecting shells", *join_geometries([shell_geometry, offset_shell]), red_shell
    )

    single_shell_mesh = builder.add_mesh("Sphere shell", *shell_geometry, blue_shell)
    amber_mesh = builder.add_mesh("Amber sphere shell", *shell_geometry, amber_shell)

    quad_positions, quad_normals, quad_uvs, quad_indices = vertical_quad(0.55, 1.35)
    pane_meshes = [
        builder.add_mesh(
            f"Stack pane {index}", quad_positions, quad_normals, quad_uvs, quad_indices, material
        )
        for index, material in enumerate(pane_materials)
    ]
    curtain_positions, curtain_normals, curtain_uvs, curtain_indices = vertical_quad(1.5, 2.2)
    curtain_mesh = builder.add_mesh(
        "Shadow curtain", curtain_positions, curtain_normals, curtain_uvs, curtain_indices, curtain
    )
    card_positions, card_normals, card_uvs, card_indices = vertical_quad(0.6, 1.2)
    masked_mesh = builder.add_mesh(
        "Mask card", card_positions, card_normals, card_uvs, card_indices, masked
    )

    ground_positions, ground_normals, ground_uvs, ground_indices = ground_plane(6.0, 3.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, ground_uvs, ground_indices, ground
    )

    # Facing the default orbit camera (35 degree yaw) keeps the pane stack
    # overlapping on screen, which is what the layering checks need.
    yaw = math.radians(35.0)
    camera_facing = (0.0, math.sin(yaw / 2.0), 0.0, math.cos(yaw / 2.0))

    roots: list[int] = []
    roots.append(builder.add_node("Ground node", mesh=ground_mesh))

    for index, translation in enumerate(
        ((-4.3, 0.45, -2.6), (-2.1, 0.45, -4.4), (4.1, 0.45, -3.2))
    ):
        roots.append(builder.add_node(f"Opaque cube {index}", mesh=cube_mesh, translation=translation))

    roots.append(
        builder.add_node("Intersecting shells node", mesh=fused_mesh, translation=(-2.6, 1.15, 0.9))
    )

    # Two nodes whose front and back faces overlap each other: the far side of
    # the left sphere is nearer than the near side of the right one, so the
    # object sort order is wrong for part of the image either way.
    roots.append(
        builder.add_node("Blue sphere node", mesh=single_shell_mesh, translation=(0.0, 1.15, 0.4))
    )
    roots.append(
        builder.add_node("Amber sphere node", mesh=amber_mesh, translation=(0.95, 1.15, 1.45))
    )

    for index, mesh in enumerate(pane_meshes):
        roots.append(
            builder.add_node(
                f"Stack pane {index}",
                mesh=mesh,
                translation=(2.9, 0.35, -1.6 + index * 0.34),
                rotation=camera_facing,
            )
        )

    # Opaque shadow casters sit behind this pane: the ground shadow has to stay
    # readable through five accumulated transparent layers.
    roots.append(
        builder.add_node(
            "Shadow curtain node",
            mesh=curtain_mesh,
            translation=(-0.4, 0.05, 3.1),
            rotation=camera_facing,
        )
    )
    roots.append(builder.add_node("Curtain caster", mesh=cube_mesh, translation=(-0.4, 0.45, 4.4)))

    roots.append(
        builder.add_node(
            "Mask card node",
            mesh=masked_mesh,
            translation=(-4.4, 0.05, 2.4),
            rotation=camera_facing,
        )
    )

    document = builder.document(roots, "mr test asset generator")
    write_glb(document, bytes(builder.binary), MODEL_DIR / "transparency_showcase.glb")


def add_punctual_lights(
    builder: GltfBuilder,
    definitions: list[dict],
    instances: list[tuple[int, int, tuple[float, float, float] | None, tuple[float, float, float] | None]],
) -> None:
    """Attach KHR_lights_punctual definitions and node instances.

    Each instance is (light index, node index, translation, aim direction);
    the aim direction is applied as a node rotation so the importer has to
    derive world position and direction from the hierarchy like any viewer.
    """
    for light, node, translation, direction in instances:
        if translation is not None:
            builder.nodes[node]["translation"] = list(translation)
        if direction is not None:
            builder.nodes[node]["rotation"] = list(quat_from_direction(direction))
        builder.nodes[node]["extensions"] = {"KHR_lights_punctual": {"light": light}}
    builder.document_extensions = {"KHR_lights_punctual": {"lights": definitions}}


def build_lights_showcase() -> None:
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Matte ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.34, 0.35, 0.37, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.92,
            },
        }
    )
    sphere = builder.add_material(
        {
            "name": "Neutral sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.8, 0.8, 1.0],
                "metallicFactor": 0.05,
                "roughnessFactor": 0.38,
            },
        }
    )
    block = builder.add_material(
        {
            "name": "Shadow block",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.62, 0.65, 0.7, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.55,
            },
        }
    )
    marker = builder.add_material(
        {
            "name": "Light marker",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.0, 0.0, 0.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 1.0,
            },
            "emissiveFactor": [4.0, 3.6, 3.0],
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(6.0, 1.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(0.62, segments=40, rings=20)
    sphere_mesh = builder.add_mesh(
        "Sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, sphere
    )
    block_positions, block_normals, block_uvs, block_indices = box(0.45)
    block_mesh = builder.add_mesh(
        "Block", block_positions, block_normals, block_uvs, block_indices, block
    )
    marker_positions, marker_normals, marker_uvs, marker_indices = uv_sphere(0.1, segments=16, rings=8)
    marker_mesh = builder.add_mesh(
        "Marker", marker_positions, marker_normals, marker_uvs, marker_indices, marker
    )

    warm_position = (-3.4, 1.7, 1.0)
    cool_position = (3.4, 1.7, -0.8)
    spot_position = (0.0, 3.4, 0.8)
    spot_target = (0.0, 0.0, -0.2)
    spot_direction = tuple(spot_target[i] - spot_position[i] for i in range(3))
    directional_direction = (0.4, -1.0, 0.35)

    roots: list[int] = [builder.add_node("Ground node", mesh=ground_mesh)]
    for index, x in enumerate((-3.2, -1.6, 0.0, 1.6, 3.2)):
        roots.append(builder.add_node(f"Sphere {index}", mesh=sphere_mesh, translation=(x, 0.62, 0.0)))
    roots.append(builder.add_node("Shadow block", mesh=block_mesh, translation=(0.0, 0.45, -2.0)))
    for name, position in (
        ("Warm marker", warm_position),
        ("Cool marker", cool_position),
        ("Spot marker", spot_position),
    ):
        roots.append(builder.add_node(name, mesh=marker_mesh, translation=position))

    directional_node = builder.add_node("Sun node")
    warm_node = builder.add_node("Warm point node")
    cool_node = builder.add_node("Cool point node")
    spot_node = builder.add_node("Spot node")
    roots.extend((directional_node, warm_node, cool_node, spot_node))

    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.96, 0.9], "intensity": 1.4},
        {
            "name": "Warm fill",
            "type": "point",
            "color": [1.0, 0.55, 0.22],
            "intensity": 26.0,
            "range": 8.0,
        },
        {
            "name": "Cool fill",
            "type": "point",
            "color": [0.32, 0.55, 1.0],
            "intensity": 26.0,
            "range": 8.0,
        },
        {
            "name": "Ceiling spot",
            "type": "spot",
            "color": [1.0, 0.93, 0.78],
            "intensity": 80.0,
            "range": 12.0,
            "spot": {"innerConeAngle": 0.28, "outerConeAngle": 0.46},
        },
    ]
    add_punctual_lights(
        builder,
        definitions,
        [
            (0, directional_node, None, directional_direction),
            (1, warm_node, warm_position, None),
            (2, cool_node, cool_position, None),
            (3, spot_node, spot_position, spot_direction),
        ],
    )

    document = builder.document(roots, "mr test asset generator")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "lights_showcase.glb")


def build_benchmark_showcase() -> None:
    """Heavy deterministic fixture for M2-10: multi-material, multi-light,
    shadows, instancing, OIT, alpha mask and texture transforms in one scene."""
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)

    albedo = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    normal = builder.add_texture(builder.add_image(make_normal(), "normal"), repeat)
    orm = builder.add_texture(builder.add_image(make_orm(), "orm"), repeat)
    alpha = builder.add_texture(builder.add_image(make_alpha(), "alpha"), clamp)
    emissive = builder.add_texture(builder.add_image(make_emissive(), "emissive"), clamp)
    ground_texture = builder.add_texture(
        builder.add_image(make_ground_albedo(), "ground albedo"), repeat
    )

    base_transform = {"offset": [0.1, -0.05], "rotation": 0.25, "scale": [1.5, 1.2]}
    normal_transform = {"offset": [-0.15, 0.2], "rotation": -0.35, "scale": [1.3, 1.3]}

    ground = builder.add_material(
        {
            "name": "Benchmark ground",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": ground_texture},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.85,
            },
        }
    )
    cube = builder.add_material(
        {
            "name": "Benchmark cube",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": albedo},
                "baseColorFactor": [0.9, 0.85, 0.75, 1.0],
                "metallicFactor": 0.15,
                "roughnessFactor": 0.55,
            },
        }
    )
    gold = builder.add_material(
        {
            "name": "Benchmark gold",
            "pbrMetallicRoughness": {
                "baseColorFactor": [1.0, 0.71, 0.29, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.16,
            },
        }
    )
    rough_metal = builder.add_material(
        {
            "name": "Benchmark rough metal",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.62, 0.63, 0.66, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.62,
            },
        }
    )
    matte = builder.add_material(
        {
            "name": "Benchmark matte",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.66, 0.08, 0.06, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.85,
            },
        }
    )
    patterned = builder.add_material(
        {
            "name": "Benchmark patterned",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(albedo, base_transform),
                "metallicRoughnessTexture": {"index": orm},
                "metallicFactor": 1.0,
                "roughnessFactor": 1.0,
            },
            "normalTexture": material_texture_info(normal, normal_transform, None),
            "occlusionTexture": {"index": orm, "strength": 1.0},
        }
    )
    glow = builder.add_material(
        {
            "name": "Benchmark emissive",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.08, 0.05, 0.03, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.5,
            },
            "emissiveFactor": [0.5, 0.25, 0.1],
            "emissiveTexture": {"index": emissive},
            "extensions": {
                "KHR_materials_emissive_strength": {"emissiveStrength": 2.0}
            },
        }
    )
    glass = builder.add_material(
        {
            "name": "Benchmark glass",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.34, 0.62, 0.88, 0.3],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.12,
            },
            "alphaMode": "BLEND",
            "doubleSided": True,
        }
    )
    masked = builder.add_material(
        {
            "name": "Benchmark mask",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": alpha},
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "alphaMode": "MASK",
            "alphaCutoff": 0.5,
        }
    )
    block = builder.add_material(
        {
            "name": "Benchmark block",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.32, 0.34, 0.38, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )

    ground_positions, ground_normals, ground_uvs, ground_indices = ground_plane(5.5, 3.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, ground_uvs, ground_indices, ground
    )

    cube_positions, cube_normals, cube_uvs, cube_indices = box(0.32)
    cube_mesh = builder.add_mesh(
        "Shared cube", cube_positions, cube_normals, cube_uvs, cube_indices, cube
    )

    sphere_geometry = uv_sphere(0.5, segments=32, rings=16)
    sphere_meshes = [
        builder.add_mesh("Gold sphere", *sphere_geometry, gold),
        builder.add_mesh("Rough metal sphere", *sphere_geometry, rough_metal),
        builder.add_mesh("Matte sphere", *sphere_geometry, matte),
        builder.add_mesh("Patterned sphere", *sphere_geometry, patterned),
        builder.add_mesh("Emissive sphere", *sphere_geometry, glow),
    ]

    block_positions, block_normals, block_uvs, block_indices = box(0.45)
    block_mesh = builder.add_mesh(
        "Shadow block", block_positions, block_normals, block_uvs, block_indices, block
    )

    pane_positions, pane_normals, pane_uvs, pane_indices = vertical_quad(0.7, 1.6)
    pane_mesh = builder.add_mesh(
        "Glass pane", pane_positions, pane_normals, pane_uvs, pane_indices, glass
    )
    mask_positions, mask_normals, mask_uvs, mask_indices = vertical_quad(0.55, 1.1)
    mask_mesh = builder.add_mesh(
        "Mask card", mask_positions, mask_normals, mask_uvs, mask_indices, masked
    )

    roots: list[int] = [builder.add_node("Ground node", mesh=ground_mesh)]

    # 8x6 instanced cube field: one mesh and one material, 48 transforms.
    for row in range(6):
        for column in range(8):
            index = row * 8 + column
            angle = math.radians(11.0 * index)
            size = 0.8 + 0.08 * ((row + column) % 4)
            roots.append(
                builder.add_node(
                    f"Cube {row}-{column}",
                    mesh=cube_mesh,
                    translation=(-4.9 + column * 1.4, 0.32 * size, -3.9 + row * 1.152),
                    rotation=(0.0, math.sin(angle / 2.0), 0.0, math.cos(angle / 2.0)),
                    scale=(size, size, size),
                )
            )

    for index, mesh in enumerate(sphere_meshes):
        roots.append(
            builder.add_node(
                f"Sphere {index}",
                mesh=mesh,
                translation=(-3.6 + index * 1.8, 0.5, 3.4),
            )
        )

    for index, translation in enumerate(
        ((4.7, 0.45, -1.2), (-4.8, 0.45, -0.4), (2.8, 0.45, -4.6))
    ):
        roots.append(
            builder.add_node(f"Shadow block {index}", mesh=block_mesh, translation=translation)
        )

    yaw = math.radians(35.0)
    camera_facing = (0.0, math.sin(yaw / 2.0), 0.0, math.cos(yaw / 2.0))
    for index in range(4):
        roots.append(
            builder.add_node(
                f"Glass pane {index}",
                mesh=pane_mesh,
                translation=(-1.05 + index * 0.7, 0.05, 4.4 + index * 0.12),
                rotation=camera_facing,
            )
        )
    roots.append(
        builder.add_node(
            "Mask card node",
            mesh=mask_mesh,
            translation=(-4.6, 0.05, 2.8),
            rotation=camera_facing,
        )
    )

    key_node = builder.add_node("Key sun node")
    warm_node = builder.add_node("Warm point node")
    cool_node = builder.add_node("Cool point node")
    fill_node = builder.add_node("Front fill node")
    overhead_node = builder.add_node("Overhead spot node")
    side_node = builder.add_node("Side spot node")
    roots.extend((key_node, warm_node, cool_node, fill_node, overhead_node, side_node))

    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.96, 0.9], "intensity": 1.6},
        {
            "name": "Warm point",
            "type": "point",
            "color": [1.0, 0.55, 0.22],
            "intensity": 35.0,
            "range": 10.0,
        },
        {
            "name": "Cool point",
            "type": "point",
            "color": [0.32, 0.55, 1.0],
            "intensity": 35.0,
            "range": 10.0,
        },
        {
            "name": "Front fill",
            "type": "point",
            "color": [1.0, 0.9, 0.8],
            "intensity": 20.0,
            "range": 9.0,
        },
        {
            "name": "Overhead spot",
            "type": "spot",
            "color": [1.0, 0.93, 0.78],
            "intensity": 120.0,
            "range": 14.0,
            "spot": {"innerConeAngle": 0.32, "outerConeAngle": 0.52},
        },
        {
            "name": "Side spot",
            "type": "spot",
            "color": [0.75, 0.85, 1.0],
            "intensity": 70.0,
            "range": 12.0,
            "spot": {"innerConeAngle": 0.26, "outerConeAngle": 0.46},
        },
    ]
    add_punctual_lights(
        builder,
        definitions,
        [
            (0, key_node, None, (0.4, -1.0, 0.35)),
            (1, warm_node, (-3.8, 2.6, 2.2), None),
            (2, cool_node, (3.8, 2.6, 1.8), None),
            (3, fill_node, (0.0, 2.4, 5.0), None),
            (4, overhead_node, (0.0, 4.8, 0.8), (0.0, -1.0, -0.16)),
            (5, side_node, (-4.8, 3.6, -3.0), (0.8, -1.0, 0.3)),
        ],
    )

    document = builder.document(roots, "mr benchmark asset generator")
    document["extensionsUsed"] = [
        "KHR_lights_punctual",
        "KHR_texture_transform",
        "KHR_materials_emissive_strength",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "benchmark_showcase.glb")


def build_oit_layers_stress() -> None:
    """300 overlapping alpha panes: fp16 accumulation and coverage stress."""
    builder = GltfBuilder()
    material = builder.add_material(
        {
            "name": "Stack layer",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.25, 0.12, 0.04],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
            "alphaMode": "BLEND",
            "doubleSided": True,
        }
    )
    positions, normals, uvs, indices = vertical_quad(1.4, 2.8)
    mesh = builder.add_mesh("Stack pane", positions, normals, uvs, indices, material)
    roots = [
        builder.add_node(
            f"Layer {index}",
            mesh=mesh,
            translation=(0.0, 0.0, -1.2 + index * 0.008),
        )
        for index in range(300)
    ]
    document = builder.document(roots, "mr OIT stress asset generator")
    write_glb(document, bytes(builder.binary), MODEL_DIR / "oit_layers_300.glb")


def build_light_probe() -> None:
    builder = GltfBuilder()
    pad = builder.add_material(
        {
            "name": "Probe pad",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.7, 0.7, 0.7, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 1.0,
            },
        }
    )
    positions, normals, _, indices = ground_plane(1.25, 1.0)
    pad_mesh = builder.add_mesh("Probe pad", positions, normals, None, indices, pad)

    roots = [
        builder.add_node("Point 16 cd at 2 m", mesh=pad_mesh, translation=(-3.2, 0.0, 0.0)),
        builder.add_node("Point 4 cd at 1 m", mesh=pad_mesh, translation=(0.0, 0.0, 0.0)),
        builder.add_node("Spot 4 cd at 1 m", mesh=pad_mesh, translation=(3.2, 0.0, 0.0)),
    ]
    point_16_node = builder.add_node("Point 16 cd node")
    point_4_node = builder.add_node("Point 4 cd node")
    spot_4_node = builder.add_node("Spot 4 cd node")
    roots.extend((point_16_node, point_4_node, spot_4_node))

    definitions = [
        {"name": "Point 16 cd", "type": "point", "color": [1.0, 1.0, 1.0], "intensity": 16.0},
        {"name": "Point 4 cd", "type": "point", "color": [1.0, 1.0, 1.0], "intensity": 4.0},
        {
            "name": "Spot 4 cd",
            "type": "spot",
            "color": [1.0, 1.0, 1.0],
            "intensity": 4.0,
            "spot": {"innerConeAngle": 0.4363323129985824, "outerConeAngle": 0.6108652381980153},
        },
    ]
    add_punctual_lights(
        builder,
        definitions,
        [
            (0, point_16_node, (-3.2, 2.0, 0.0), None),
            (1, point_4_node, (0.0, 1.0, 0.0), None),
            (2, spot_4_node, (3.2, 1.0, 0.0), (0.0, -1.0, 0.0)),
        ],
    )

    document = builder.document(roots, "mr test asset generator")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "light_probe.glb")


def build_material_extensions_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)
    albedo = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    normal = builder.add_texture(builder.add_image(make_normal(), "normal"), repeat)
    alpha = builder.add_texture(builder.add_image(make_alpha(), "alpha"), clamp)
    emissive = builder.add_texture(builder.add_image(make_emissive(), "emissive"), clamp)

    base_transform = {"offset": [0.15, -0.1], "rotation": 0.45, "scale": [1.6, 1.2]}
    normal_transform = {"offset": [-0.2, 0.3], "rotation": -0.3, "scale": [1.4, 1.4]}
    mask_transform = {"offset": [0.12, 0.05], "rotation": -0.5, "scale": [1.25, 0.8]}
    emissive_transform = {"offset": [0.1, 0.2], "rotation": 0.2, "scale": [1.5, 1.5]}

    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.32, 0.34, 0.37, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    patterned = builder.add_material(
        {
            "name": "Transformed pattern",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(albedo, base_transform),
                "metallicFactor": 0.05,
                "roughnessFactor": 0.42,
            },
            "normalTexture": material_texture_info(normal, normal_transform),
        }
    )
    cutout = builder.add_material(
        {
            "name": "Transformed mask",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(alpha, mask_transform),
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "alphaMode": "MASK",
            "alphaCutoff": 0.5,
            "doubleSided": True,
        }
    )
    glow = builder.add_material(
        {
            "name": "Emissive strength",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.02, 0.02, 0.025, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.85,
            },
            "emissiveTexture": material_texture_info(emissive, emissive_transform),
            "emissiveFactor": [0.25, 0.25, 0.25],
            "extensions": {
                "KHR_materials_emissive_strength": {"emissiveStrength": 4.0}
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(5.0, 1.5)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(0.8, segments=40, rings=20)
    sphere_mesh = builder.add_mesh(
        "Patterned sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, patterned
    )
    glow_mesh = builder.add_mesh(
        "Glow sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, glow
    )
    mask_positions, mask_normals, mask_uvs, mask_indices = vertical_quad(1.15, 2.3)
    mask_mesh = builder.add_mesh(
        "Mask quad", mask_positions, mask_normals, mask_uvs, mask_indices, cutout
    )

    roots = [
        builder.add_node("Ground node", mesh=ground_mesh),
        builder.add_node("Patterned sphere node", mesh=sphere_mesh, translation=(-2.0, 1.0, 0.2)),
        builder.add_node(
            "Mask node",
            mesh=mask_mesh,
            translation=(0.2, 1.7, -0.4),
            rotation=(-0.7071067811865476, 0.0, 0.0, 0.7071067811865476),
        ),
        builder.add_node("Glow node", mesh=glow_mesh, translation=(2.3, 1.0, 0.1)),
    ]
    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.96, 0.9], "intensity": 1.6}],
        [(0, sun_node, None, (0.45, -1.0, 0.35))],
    )

    document = builder.document(roots, "mr test asset generator")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    ]
    document["extensionsRequired"] = [
        "KHR_texture_transform",
        "KHR_materials_emissive_strength",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "material_extensions_showcase.glb")


def build_uv_transform_equivalence() -> None:
    """Same appearance twice: KHR_texture_transform + emissiveStrength vs baked UVs."""
    transform = {"offset": [0.25, -0.125], "rotation": 0.35, "scale": [1.75, 1.25]}
    albedo_png = make_albedo()
    normal_png = make_normal()
    emissive_png = make_emissive()
    positions, normals, uvs, indices = uv_sphere(1.0, segments=48, rings=24)
    tangents = uv_sphere_tangents(segments=48, rings=24)
    corrected_tangents = uv_sphere_tangents(segments=48, rings=24, transform=transform)

    variants = (
        (False, None, "uv_transform_extended.glb"),
        (True, None, "uv_transform_baked.glb"),
        (False, tangents, "uv_transform_tangents_extended.glb"),
        (True, corrected_tangents, "uv_transform_tangents_baked.glb"),
    )
    for baked, mesh_tangents, name in variants:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        albedo = builder.add_texture(builder.add_image(albedo_png, "albedo"), repeat)
        normal = builder.add_texture(builder.add_image(normal_png, "normal"), repeat)
        emissive = builder.add_texture(builder.add_image(emissive_png, "emissive"), repeat)
        texture_uvs = transform_uvs(uvs, transform) if baked else uvs
        material = builder.add_material(
            {
                "name": "Baked" if baked else "Transformed",
                "pbrMetallicRoughness": {
                    "baseColorTexture": material_texture_info(
                        albedo, None if baked else transform
                    ),
                    "metallicFactor": 0.15,
                    "roughnessFactor": 0.5,
                },
                "normalTexture": material_texture_info(
                    normal, None if baked else transform
                ),
                "emissiveTexture": material_texture_info(
                    emissive, None if baked else transform
                ),
                "emissiveFactor": [1.0, 1.0, 1.0] if baked else [0.25, 0.25, 0.25],
                "extensions": {}
                if baked
                else {"KHR_materials_emissive_strength": {"emissiveStrength": 4.0}},
            }
        )
        mesh = builder.add_mesh(
            "Sphere",
            positions,
            normals,
            texture_uvs,
            indices,
            material,
            tangents=mesh_tangents,
        )
        root = builder.add_node("Sphere node", mesh=mesh)
        document = builder.document([root], "mr material extension fixtures")
        if not baked:
            document["extensionsUsed"] = [
                "KHR_texture_transform",
                "KHR_materials_emissive_strength",
            ]
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)


def build_material_extension_fixtures() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    texture = builder.add_texture(
        builder.add_image(make_material_checker(), "checker"), repeat
    )

    transforms = {
        "baseColor": {"offset": [0.25, -0.5], "rotation": 0.5, "scale": [2.0, 3.0]},
        "metallicRoughness": {"offset": [-0.125, 0.75], "scale": [0.5, 1.5]},
        "normal": {"rotation": -0.25, "scale": [1.0, 2.0]},
        "occlusion": {"offset": [0.5, 0.5], "scale": [2.0, 2.0]},
        "emissive": {"offset": [-0.25, 0.25], "rotation": 1.0, "scale": [1.5, 0.75]},
    }

    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(texture),
                "metallicFactor": 0.0,
                "roughnessFactor": 0.8,
            },
        }
    )
    extended = builder.add_material(
        {
            "name": "Extended",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(texture, transforms["baseColor"]),
                "metallicRoughnessTexture": material_texture_info(
                    texture, transforms["metallicRoughness"]
                ),
                "metallicFactor": 0.4,
                "roughnessFactor": 0.6,
            },
            "normalTexture": material_texture_info(texture, transforms["normal"]),
            "occlusionTexture": material_texture_info(texture, transforms["occlusion"]),
            "emissiveTexture": material_texture_info(texture, transforms["emissive"]),
            "emissiveFactor": [0.25, 0.5, 0.75],
            "alphaMode": "MASK",
            "extensions": {
                "KHR_materials_emissive_strength": {"emissiveStrength": 4.0}
            },
        }
    )
    default_strength = builder.add_material(
        {
            "name": "Emissive default",
            "emissiveFactor": [0.5, 0.25, 0.125],
            "extensions": {"KHR_materials_emissive_strength": {}},
        }
    )

    positions, normals, uvs, indices = box(0.5)
    roots = []
    for index, material in enumerate((plain, extended, default_strength)):
        mesh = builder.add_mesh(f"Box {index}", positions, normals, uvs, indices, material)
        roots.append(builder.add_node(f"Box {index}", mesh=mesh, translation=(index * 1.5, 0.0, 0.0)))

    document = builder.document(roots, "mr material extension fixtures")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_emissive_strength",
    ]
    document["extensionsRequired"] = [
        "KHR_texture_transform",
        "KHR_materials_emissive_strength",
    ]
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "material_extensions.glb")

    override = GltfBuilder()
    override_repeat = override.add_sampler(repeat=True)
    override_texture = override.add_texture(
        override.add_image(make_material_checker(), "checker"), override_repeat
    )
    override_material = override.add_material(
        {
            "name": "TexCoord override",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(
                    override_texture, {"offset": [0.1, 0.2]}, tex_coord=1
                )
            },
        }
    )
    positions, normals, uvs, indices = box(0.5)
    mesh = override.add_mesh("Box", positions, normals, uvs, indices, override_material)
    root = override.add_node("Box", mesh=mesh)
    document = override.document([root], "mr material extension fixtures")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_emissive_strength",
    ]
    write_glb(document, bytes(override.binary), FIXTURE_DIR / "material_texcoord_override.glb")

    def write_failure(name: str, make_material) -> None:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        texture = builder.add_texture(
            builder.add_image(make_material_checker(), "checker"), repeat
        )
        material_index = builder.add_material(make_material(texture))
        positions, normals, uvs, indices = box(0.5)
        mesh = builder.add_mesh("Box", positions, normals, uvs, indices, material_index)
        root = builder.add_node("Box", mesh=mesh)
        document = builder.document([root], "mr material extension fixtures")
        document["extensionsUsed"] = [
            "KHR_texture_transform",
            "KHR_materials_emissive_strength",
        ]
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    def broken_texture(texture: int, transform: dict) -> dict:
        return {
            "name": "Broken",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(texture, transform)
            },
        }

    write_failure(
        "material_bad_transform_offset.glb",
        lambda texture: broken_texture(texture, {"offset": [0.25]}),
    )
    write_failure(
        "material_bad_transform_scale.glb",
        lambda texture: broken_texture(texture, {"scale": [1.0, "wide"]}),
    )
    write_failure(
        "material_bad_transform_rotation.glb",
        lambda texture: broken_texture(texture, {"rotation": "quarter"}),
    )
    write_failure(
        "material_bad_transform_texcoord.glb",
        lambda texture: broken_texture(texture, {"texCoord": 1.5}),
    )
    write_failure(
        "material_bad_emissive_strength.glb",
        lambda texture: {
            "name": "Broken",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(texture)
            },
            "emissiveFactor": [1.0, 1.0, 1.0],
            "extensions": {
                "KHR_materials_emissive_strength": {"emissiveStrength": -1.0}
            },
        },
    )


def build_minimal_cube() -> None:
    builder = GltfBuilder()
    material = builder.add_material(
        {
            "name": "Orange",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.35, 0.08, 1.0],
                "metallicFactor": 0.1,
                "roughnessFactor": 0.45,
            },
        }
    )
    positions, normals, uvs, indices = box(0.75)
    mesh = builder.add_mesh("Cube", positions, normals, uvs, indices, material)
    root = builder.add_node("Cube node", mesh=mesh)
    document = builder.document([root], "mr test asset generator")
    write_glb(document, bytes(builder.binary), MODEL_DIR / "minimal_cube.glb")


def build_external_asset() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    albedo_image = builder.add_image(make_albedo(), "external albedo")
    albedo_texture = builder.add_texture(albedo_image, repeat)
    material = builder.add_material(
        {
            "name": "External texture",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": albedo_texture},
                "metallicFactor": 0.2,
                "roughnessFactor": 0.55,
            },
        }
    )
    positions, normals, uvs, indices = box(0.8)
    mesh = builder.add_mesh("Cube", positions, normals, uvs, indices, material)
    root = builder.add_node("External cube", mesh=mesh)
    document = builder.document([root], "mr test asset generator")

    directory = MODEL_DIR / "外部 资产"
    directory.mkdir(parents=True, exist_ok=True)
    bin_name = "网格 数据.bin"
    image_name = "纹理 图像.png"
    (directory / bin_name).write_bytes(bytes(builder.binary))
    image = builder.images[albedo_image]
    view = builder.buffer_views[image["bufferView"]]
    start = view["byteOffset"]
    png = bytes(builder.binary[start : start + view["byteLength"]])
    (directory / image_name).write_bytes(png)

    document = json.loads(json.dumps(document, ensure_ascii=False))
    document["buffers"][0]["uri"] = "网格%20数据.bin"
    for image_document in document["images"]:
        image_document.pop("bufferView", None)
        image_document.pop("mimeType", None)
        image_document["uri"] = "纹理%20图像.png"

    path = directory / "外部场景.gltf"
    path.write_text(json.dumps(document, indent=2, ensure_ascii=False), encoding="utf-8")


def data_uri(data: bytes) -> str:
    return "data:application/octet-stream;base64," + base64.b64encode(data).decode("ascii")


def build_fixtures() -> None:
    FIXTURE_DIR.mkdir(parents=True, exist_ok=True)

    builder = GltfBuilder()
    material = builder.add_material(
        {"name": "Default", "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.8}}
    )
    positions, normals, uvs, indices = box(0.5)
    mesh = builder.add_mesh("Cube", positions, normals, uvs, indices, material)
    root = builder.add_node("Cube", mesh=mesh)
    document = builder.document([root], "mr fixtures")
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "minimal_cube.glb")

    positions = [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
    position_bytes = b"".join(struct.pack("<3f", *p) for p in positions)
    index_bytes = struct.pack("<3H", 0, 1, 2)
    buffer = bytearray()
    buffer.extend(position_bytes)
    buffer.extend(index_bytes)
    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [
            {
                "primitives": [
                    {
                        "attributes": {"POSITION": 0},
                        "indices": 1,
                        "material": 0,
                        "mode": 5,
                    }
                ]
            }
        ],
        "materials": [{"name": "Default"}],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
                "min": [-1.0, 0.0, 0.0],
                "max": [1.0, 1.0, 0.0],
            },
            {"bufferView": 1, "componentType": COMPONENT_UINT16, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(position_bytes)},
            {"buffer": 0, "byteOffset": len(position_bytes), "byteLength": len(index_bytes)},
        ],
        "buffers": [{"byteLength": len(buffer), "uri": data_uri(bytes(buffer))}],
    }
    (FIXTURE_DIR / "triangles_strip.gltf").write_text(
        json.dumps(document, indent=2), encoding="utf-8"
    )

    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [
            {
                "primitives": [
                    {
                        "attributes": {"POSITION": 0, "TEXCOORD_0": 1},
                        "indices": 2,
                        "material": 0,
                    }
                ]
            }
        ],
        "materials": [
            {
                "name": "Broken",
                "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
            }
        ],
        "textures": [{"source": 0}],
        "images": [{"uri": "不存在的纹理.png"}],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
                "min": [-1.0, 0.0, 0.0],
                "max": [1.0, 1.0, 0.0],
            },
            {"bufferView": 2, "componentType": COMPONENT_FLOAT, "count": 3, "type": "VEC2"},
            {"bufferView": 1, "componentType": COMPONENT_UINT16, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36},
            {"buffer": 0, "byteOffset": 36, "byteLength": 6},
            {"buffer": 0, "byteOffset": 44, "byteLength": 24},
        ],
        "buffers": [
            {
                "byteLength": 68,
                "uri": data_uri(
                    position_bytes
                    + struct.pack("<3H", 0, 1, 2)
                    + struct.pack("<6f", 0, 0, 1, 0, 0, 1)
                ),
            }
        ],
    }
    (FIXTURE_DIR / "missing_image.gltf").write_text(
        json.dumps(document, indent=2, ensure_ascii=False), encoding="utf-8"
    )

    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [
            {
                "primitives": [
                    {
                        "attributes": {"POSITION": 0},
                        "indices": 1,
                        "material": 0,
                    }
                ]
            }
        ],
        "materials": [{"name": "Default"}],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 4,
                "type": "VEC3",
            },
            {"bufferView": 1, "componentType": COMPONENT_UINT16, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 12},
            {"buffer": 0, "byteOffset": 12, "byteLength": 6},
        ],
        "buffers": [{"byteLength": 18, "uri": data_uri(bytes(18))}],
    }
    (FIXTURE_DIR / "bad_accessor.gltf").write_text(
        json.dumps(document, indent=2), encoding="utf-8"
    )

    document = {
        "asset": {"version": "2.0"},
        "extensionsRequired": ["KHR_draco_mesh_compression"],
        "extensionsUsed": ["KHR_draco_mesh_compression"],
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{}],
    }
    (FIXTURE_DIR / "required_extension.gltf").write_text(
        json.dumps(document, indent=2), encoding="utf-8"
    )

    sparse_positions = [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
    sparse_values = b"".join(struct.pack("<3f", *p) for p in sparse_positions)
    base_positions = bytes(36)
    sparse_indices = struct.pack("<3H", 0, 1, 2)
    triangle_indices = struct.pack("<3H", 0, 1, 2)
    buffer = base_positions + sparse_indices + b"\x00\x00" + sparse_values + triangle_indices
    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [
            {
                "primitives": [
                    {
                        "attributes": {"POSITION": 0},
                        "indices": 1,
                        "material": 0,
                    }
                ]
            }
        ],
        "materials": [{"name": "Sparse"}],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
                "sparse": {
                    "count": 3,
                    "indices": {"bufferView": 1, "componentType": COMPONENT_UINT16},
                    "values": {"bufferView": 2},
                },
            },
            {"bufferView": 3, "componentType": COMPONENT_UINT16, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36},
            {"buffer": 0, "byteOffset": 36, "byteLength": 6},
            {"buffer": 0, "byteOffset": 44, "byteLength": 36},
            {"buffer": 0, "byteOffset": 80, "byteLength": 6},
        ],
        "buffers": [{"byteLength": len(buffer), "uri": data_uri(buffer)}],
    }
    (FIXTURE_DIR / "sparse.gltf").write_text(
        json.dumps(document, indent=2), encoding="utf-8"
    )

    positions = [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
    position_bytes = b"".join(struct.pack("<3f", *p) for p in positions)
    index_bytes = struct.pack("<3H", 0, 1, 2)
    buffer = position_bytes + index_bytes
    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [
            {
                "primitives": [
                    {
                        "attributes": {"POSITION": 0},
                        "indices": 1,
                        "material": 0,
                    }
                ]
            }
        ],
        "materials": [{"name": "No normals"}],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
                "min": [-1.0, 0.0, 0.0],
                "max": [1.0, 1.0, 0.0],
            },
            {"bufferView": 1, "componentType": COMPONENT_UINT16, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36},
            {"buffer": 0, "byteOffset": 36, "byteLength": 6},
        ],
        "buffers": [{"byteLength": len(buffer), "uri": data_uri(buffer)}],
    }
    (FIXTURE_DIR / "missing_normals.gltf").write_text(
        json.dumps(document, indent=2), encoding="utf-8"
    )

    stride = 32
    interleaved = bytearray()
    interleaved_vertices = [
        ((-1.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0, 0), (255, 255, 255, 255)),
        ((1.0, 0.0, 0.0), (0.0, 0.0, 1.0), (65535, 0), (255, 128, 0, 255)),
        ((0.0, 1.0, 0.0), (0.0, 0.0, 1.0), (0, 65535), (64, 0, 255, 128)),
    ]
    for index, (position, normal, uv, color) in enumerate(interleaved_vertices):
        interleaved.extend(struct.pack("<3f", *position))
        interleaved.extend(struct.pack("<3f", *normal))
        interleaved.extend(struct.pack("<2H", *uv))
        interleaved.extend(struct.pack("<4B", *color))
        assert len(interleaved) == stride * (index + 1)
    interleaved_indices = struct.pack("<3B", 0, 1, 2)
    interleaved_buffer = bytes(interleaved) + interleaved_indices
    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0}],
        "meshes": [
            {
                "primitives": [
                    {
                        "attributes": {
                            "POSITION": 0,
                            "NORMAL": 1,
                            "TEXCOORD_0": 2,
                            "COLOR_0": 3,
                        },
                        "indices": 4,
                        "material": 0,
                    }
                ]
            }
        ],
        "materials": [{"name": "Interleaved"}],
        "accessors": [
            {
                "bufferView": 0,
                "byteOffset": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
                "min": [-1.0, 0.0, 0.0],
                "max": [1.0, 1.0, 0.0],
            },
            {
                "bufferView": 0,
                "byteOffset": 12,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
            },
            {
                "bufferView": 0,
                "byteOffset": 24,
                "componentType": COMPONENT_UINT16,
                "count": 3,
                "type": "VEC2",
                "normalized": True,
            },
            {
                "bufferView": 0,
                "byteOffset": 28,
                "componentType": COMPONENT_UINT8,
                "count": 3,
                "type": "VEC4",
                "normalized": True,
            },
            {"bufferView": 1, "componentType": COMPONENT_UINT8, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {
                "buffer": 0,
                "byteOffset": 0,
                "byteLength": len(interleaved),
                "byteStride": stride,
                "target": TARGET_ARRAY_BUFFER,
            },
            {
                "buffer": 0,
                "byteOffset": len(interleaved),
                "byteLength": len(interleaved_indices),
                "target": TARGET_ELEMENT_ARRAY_BUFFER,
            },
        ],
        "buffers": [{"byteLength": len(interleaved_buffer), "uri": data_uri(interleaved_buffer)}],
    }
    (FIXTURE_DIR / "interleaved_normalized.gltf").write_text(
        json.dumps(document, indent=2), encoding="utf-8"
    )

    triangle_positions = [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
    triangle_position_bytes = b"".join(struct.pack("<3f", *p) for p in triangle_positions)
    triangle_buffer = triangle_position_bytes + struct.pack("<3H", 0, 1, 2)
    triangle_document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"nodes": [0, 1, 3, 4]}],
        "nodes": [
            {"mesh": 0},
            {
                "rotation": [0.0, math.sin(math.pi / 4.0), 0.0, math.cos(math.pi / 4.0)],
                "children": [2],
            },
            {
                "translation": [0.0, 2.0, 1.0],
                "extensions": {"KHR_lights_punctual": {"light": 1}},
            },
            {
                "rotation": [0.0, math.sin(math.pi / 4.0), 0.0, math.cos(math.pi / 4.0)],
                "extensions": {"KHR_lights_punctual": {"light": 0}},
            },
            {
                "translation": [2.0, 3.0, 0.0],
                "extensions": {"KHR_lights_punctual": {"light": 2}},
            },
        ],
        "meshes": [
            {
                "primitives": [
                    {"attributes": {"POSITION": 0}, "indices": 1, "material": 0}
                ]
            }
        ],
        "materials": [{"name": "Default"}],
        "accessors": [
            {
                "bufferView": 0,
                "componentType": COMPONENT_FLOAT,
                "count": 3,
                "type": "VEC3",
                "min": [-1.0, 0.0, 0.0],
                "max": [1.0, 1.0, 0.0],
            },
            {"bufferView": 1, "componentType": COMPONENT_UINT16, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(triangle_position_bytes)},
            {
                "buffer": 0,
                "byteOffset": len(triangle_position_bytes),
                "byteLength": 6,
            },
        ],
        "buffers": [{"byteLength": len(triangle_buffer), "uri": data_uri(triangle_buffer)}],
        "extensionsUsed": ["KHR_lights_punctual"],
        "extensionsRequired": ["KHR_lights_punctual"],
        "extensions": {
            "KHR_lights_punctual": {
                "lights": [
                    {
                        "name": "Directional",
                        "type": "directional",
                        "color": [1.0, 0.9, 0.8],
                        "intensity": 3.0,
                    },
                    {
                        "name": "Point",
                        "type": "point",
                        "color": [0.8, 0.9, 1.0],
                        "intensity": 25.0,
                        "range": 12.0,
                    },
                    {
                        "name": "Spot",
                        "type": "spot",
                        "intensity": 40.0,
                        "spot": {"innerConeAngle": 0.3, "outerConeAngle": 0.5},
                    },
                ]
            }
        },
    }
    (FIXTURE_DIR / "lights_punctual.gltf").write_text(
        json.dumps(triangle_document, indent=2), encoding="utf-8"
    )

    def write_light_failure(name: str, lights: list[dict], light_index: int) -> None:
        document = {
            "asset": {"version": "2.0"},
            "scene": 0,
            "scenes": [{"nodes": [0]}],
            "nodes": [{"extensions": {"KHR_lights_punctual": {"light": light_index}}}],
            "extensionsUsed": ["KHR_lights_punctual"],
            "extensions": {"KHR_lights_punctual": {"lights": lights}},
        }
        (FIXTURE_DIR / name).write_text(json.dumps(document, indent=2), encoding="utf-8")

    write_light_failure(
        "light_bad_index.gltf",
        [{"type": "point", "intensity": 1.0}],
        1,
    )
    write_light_failure(
        "light_bad_cone.gltf",
        [{"type": "spot", "spot": {"innerConeAngle": 0.6, "outerConeAngle": 0.4}}],
        0,
    )
    write_light_failure("light_bad_type.gltf", [{"type": "area"}], 0)


def main() -> None:
    MODELS = MODEL_DIR
    MODELS.mkdir(parents=True, exist_ok=True)
    build_pbr_showcase()
    build_instance_showcase()
    build_transparency_showcase()
    build_lights_showcase()
    build_light_probe()
    build_benchmark_showcase()
    build_oit_layers_stress()
    build_material_extensions_showcase()
    build_uv_transform_equivalence()
    build_material_extension_fixtures()
    build_minimal_cube()
    build_external_asset()
    build_fixtures()
    print(f"Generated glTF assets under {MODEL_DIR} and {FIXTURE_DIR}")


if __name__ == "__main__":
    main()
