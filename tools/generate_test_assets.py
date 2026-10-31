#!/usr/bin/env python3
"""Generate the small, license-free glTF assets used by mr tests and the default scene."""

from __future__ import annotations

import base64
import copy
import json
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
MODEL_DIR = ROOT / "assets" / "models"
FIXTURE_DIR = ROOT / "tests" / "fixtures"

COMPONENT_INT8 = 5120
COMPONENT_UINT8 = 5121
COMPONENT_INT16 = 5122
COMPONENT_UINT16 = 5123
COMPONENT_INT32 = 5124
COMPONENT_UINT32 = 5125
COMPONENT_FLOAT = 5126
TARGET_ARRAY_BUFFER = 34962
TARGET_ELEMENT_ARRAY_BUFFER = 34963

STRUCT_CODES = {
    COMPONENT_INT8: "b",
    COMPONENT_UINT8: "B",
    COMPONENT_INT16: "h",
    COMPONENT_UINT16: "H",
    COMPONENT_INT32: "i",
    COMPONENT_UINT32: "I",
    COMPONENT_FLOAT: "f",
}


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
        self.animations: list[dict] = []
        self.skins: list[dict] = []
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
        joint_sets: list[list[tuple[int, int, int, int]]] | None = None,
        weight_sets: list[list[tuple[int, int, int, int]]] | None = None,
    ) -> int:
        if (joint_sets is None) != (weight_sets is None):
            raise ValueError("joint_sets and weight_sets must be provided together")
        if joint_sets is not None and weight_sets is not None:
            if len(joint_sets) != len(weight_sets):
                raise ValueError("joint_sets and weight_sets must have the same length")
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
        if joint_sets is not None and weight_sets is not None:
            for set_index, (joint_rows, weight_rows) in enumerate(
                zip(joint_sets, weight_sets)
            ):
                if len(joint_rows) != len(positions) or len(weight_rows) != len(positions):
                    raise ValueError("joint and weight sets need one row per vertex")
                joint_bytes = b"".join(struct.pack("<4B", *row) for row in joint_rows)
                joint_view = self.add_view(joint_bytes, TARGET_ARRAY_BUFFER)
                attributes[f"JOINTS_{set_index}"] = self.add_accessor(
                    joint_view, COMPONENT_UINT8, len(joint_rows), "VEC4"
                )
                weight_bytes = b"".join(
                    struct.pack("<4B", *row) for row in weight_rows
                )
                weight_view = self.add_view(weight_bytes, TARGET_ARRAY_BUFFER)
                attributes[f"WEIGHTS_{set_index}"] = self.add_accessor(
                    weight_view,
                    COMPONENT_UINT8,
                    len(weight_rows),
                    "VEC4",
                    normalized=True,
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
        matrix: list[float] | None = None,
        skin: int | None = None,
        children: list[int] | None = None,
        extras: dict | None = None,
        extensions: dict | None = None,
    ) -> int:
        node: dict = {"name": name}
        if mesh is not None:
            node["mesh"] = mesh
        if skin is not None:
            node["skin"] = skin
        if translation is not None:
            node["translation"] = list(translation)
        if rotation is not None:
            node["rotation"] = list(rotation)
        if scale is not None:
            node["scale"] = list(scale)
        if matrix is not None:
            node["matrix"] = list(matrix)
        if children:
            node["children"] = children
        if extras is not None:
            node["extras"] = extras
        if extensions is not None:
            node["extensions"] = extensions
        self.nodes.append(node)
        return len(self.nodes) - 1

    def add_skin(
        self,
        joints: list[int],
        inverse_bind_matrices: list[list[float]] | None = None,
    ) -> int:
        """Add a skin. Matrices are column-major, matching glTF/GLM."""
        skin: dict = {"joints": list(joints)}
        if inverse_bind_matrices is not None:
            if len(inverse_bind_matrices) != len(joints):
                raise ValueError("one inverse bind matrix is required per joint")
            data = b"".join(
                struct.pack("<16f", *matrix) for matrix in inverse_bind_matrices
            )
            view = self.add_view(data)
            skin["inverseBindMatrices"] = self.add_accessor(
                view, COMPONENT_FLOAT, len(inverse_bind_matrices), "MAT4"
            )
        self.skins.append(skin)
        return len(self.skins) - 1

    def add_animation(
        self,
        name: str,
        tracks: list[dict],
    ) -> int:
        """Add a clip.

        Each track is {"node", "path", "times", "values", "interpolation"}.
        values holds one tuple per key, or three (in-tangent, value, out-tangent)
        per key for CUBICSPLINE; weights tracks use plain floats, one per target
        per key and may set "weight_targets" for more than one target.
        """
        samplers: list[dict] = []
        channels: list[dict] = []
        for track in tracks:
            path = track["path"]
            times = track["times"]
            values = track["values"]
            interpolation = track.get("interpolation", "LINEAR")
            per_key = int(track.get("weight_targets", 1)) if path == "weights" else 1
            if interpolation == "CUBICSPLINE":
                expected = len(times) * 3 * per_key
            else:
                expected = len(times) * per_key
            if len(values) != expected:
                raise ValueError(
                    f"{name}/{path}: {len(values)} values for {len(times)} keys ({interpolation})"
                )

            time_bytes = b"".join(struct.pack("<f", float(time)) for time in times)
            time_view = self.add_view(time_bytes)
            time_accessor = self.add_accessor(
                time_view,
                COMPONENT_FLOAT,
                len(times),
                "SCALAR",
                minimum=[min(times)],
                maximum=[max(times)],
            )

            if path == "rotation":
                components = 4
                type_name = "VEC4"
                rows = [tuple(float(component) for component in value) for value in values]
            elif path in ("translation", "scale"):
                components = 3
                type_name = "VEC3"
                rows = [tuple(float(component) for component in value) for value in values]
            else:
                components = 1
                type_name = "SCALAR"
                rows = [(float(value),) for value in values]
            if any(len(row) != components for row in rows):
                raise ValueError(f"{name}/{path}: expected {components} components per value")

            value_bytes = b"".join(
                struct.pack("<" + "f" * components, *row) for row in rows
            )
            value_view = self.add_view(value_bytes)
            value_accessor = self.add_accessor(
                value_view,
                COMPONENT_FLOAT,
                len(rows),
                type_name,
            )
            samplers.append(
                {
                    "input": time_accessor,
                    "output": value_accessor,
                    "interpolation": interpolation,
                }
            )
            channels.append(
                {
                    "sampler": len(samplers) - 1,
                    "target": {"node": track["node"], "path": path},
                }
            )

        self.animations.append(
            {"name": name, "samplers": samplers, "channels": channels}
        )
        return len(self.animations) - 1

    def document(self, root_nodes: list[int], generator: str) -> dict:
        self.scenes.append({"name": "Scene", "nodes": root_nodes})
        document = {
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
        if self.animations:
            document["animations"] = self.animations
        if self.skins:
            document["skins"] = self.skins
        return document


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


def component_count(type_name: str) -> int:
    return {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[type_name]


def typed_buffer_view(
    builder: GltfBuilder,
    rows,
    type_name: str,
    component_type: int,
    *,
    target: int | None = TARGET_ARRAY_BUFFER,
) -> int:
    """Packs typed rows into a bufferView. Elements are padded to the four byte
    vertex alignment the spec asks for and byteStride records the padding."""
    components = component_count(type_name)
    code = STRUCT_CODES[component_type]
    element = struct.calcsize("<" + code * components)
    stride = (element + 3) // 4 * 4
    data = bytearray()
    for row in rows:
        values = [
            float(value) if component_type == COMPONENT_FLOAT else int(value)
            for value in row
        ]
        data.extend(struct.pack("<" + code * components, *values))
        data.extend(b"\x00" * (stride - element))
    return builder.add_view(
        bytes(data), target, byte_stride=(stride if stride != element else None)
    )


def typed_accessor(
    builder: GltfBuilder,
    rows,
    type_name: str,
    component_type: int,
    *,
    normalized: bool = False,
    bounds: bool = False,
) -> int:
    view = typed_buffer_view(builder, rows, type_name, component_type)
    minimum = maximum = None
    if bounds:
        # The spec stores min/max in the accessor's own (quantized) units; the
        # importer ignores them and computes the AABB from decoded positions.
        components = component_count(type_name)
        minimum = [min(row[i] for row in rows) for i in range(components)]
        maximum = [max(row[i] for row in rows) for i in range(components)]
    return builder.add_accessor(
        view,
        component_type,
        len(rows),
        type_name,
        normalized=normalized,
        minimum=minimum,
        maximum=maximum,
    )


def add_index_accessor(builder: GltfBuilder, indices: list[int]) -> int:
    if max(indices) < 65536:
        data = b"".join(struct.pack("<H", index) for index in indices)
        component_type = COMPONENT_UINT16
    else:
        data = b"".join(struct.pack("<I", index) for index in indices)
        component_type = COMPONENT_UINT32
    view = builder.add_view(data, TARGET_ELEMENT_ARRAY_BUFFER)
    return builder.add_accessor(view, component_type, len(indices), "SCALAR")


def round_half_away(value: float) -> int:
    return (
        int(math.floor(value + 0.5))
        if value >= 0.0
        else -int(math.floor(-value + 0.5))
    )


def quantize_component(value: float, component_type: int, normalized: bool = True) -> int:
    if not normalized:
        return round_half_away(value)
    if component_type == COMPONENT_INT8:
        return max(-127, min(127, round_half_away(value * 127.0)))
    if component_type == COMPONENT_UINT8:
        return max(0, min(255, round_half_away(value * 255.0)))
    if component_type == COMPONENT_INT16:
        return max(-32767, min(32767, round_half_away(value * 32767.0)))
    if component_type == COMPONENT_UINT16:
        return max(0, min(65535, round_half_away(value * 65535.0)))
    raise ValueError(f"component type {component_type} does not normalize")


def decode_component(value: int, component_type: int, normalized: bool) -> float:
    """The importer's decode, mirrored so the float twins can store exactly the
    values the renderer will see."""
    if not normalized:
        return float(value)
    if component_type == COMPONENT_INT8:
        return max(value / 127.0, -1.0)
    if component_type == COMPONENT_UINT8:
        return value / 255.0
    if component_type == COMPONENT_INT16:
        return max(value / 32767.0, -1.0)
    if component_type == COMPONENT_UINT16:
        return value / 65535.0
    if component_type == COMPONENT_UINT32:
        return value / 4294967295.0
    raise ValueError(f"component type {component_type} does not normalize")


def float32(value: float) -> float:
    """Rounds a Python double to the float the importer stores after decode."""
    return struct.unpack("<f", struct.pack("<f", value))[0]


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


def ground_rect(min_x: float, max_x: float, min_z: float, max_z: float, tile_size: float = 2.0):
    """Axis-aligned ground quad whose UVs keep ground_plane's texel density."""
    positions = [
        (min_x, 0.0, min_z),
        (min_x, 0.0, max_z),
        (max_x, 0.0, max_z),
        (max_x, 0.0, min_z),
    ]
    tiles_u = (max_x - min_x) / tile_size
    tiles_v = (max_z - min_z) / tile_size
    normals = [(0.0, 1.0, 0.0)] * 4
    uvs = [(0.0, 0.0), (0.0, tiles_v), (tiles_u, tiles_v), (tiles_u, 0.0)]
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


def make_coat_normal() -> bytes:
    """Low-amplitude tangent-space ripple so a coat keeps its base visible.

    make_normal() is deliberately steep for geometric detail tests; used as a
    clearcoat normal it turns the layer almost edge-on and the coat Fresnel
    darkens the whole base. This map stays under ~25 degrees of tilt.
    """
    image = Image.new("RGB", (128, 128))
    pixels = image.load()
    frequency = 2.0

    def height(u: float, v: float) -> float:
        return 0.02 * math.sin(2.0 * math.pi * frequency * u) * math.sin(
            2.0 * math.pi * frequency * v
        ) + 0.008 * math.cos(2.0 * math.pi * 3.0 * (u + v))

    step = 1.0 / 128.0
    for y in range(128):
        for x in range(128):
            u = x / 128.0
            v = y / 128.0
            dx = (height(u + step, v) - height(u - step, v)) / (2.0 * step)
            dy = (height(u, v + step) - height(u, v - step)) / (2.0 * step)
            nx = -dx
            ny = -dy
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


def make_anisotropy_flow() -> bytes:
    """RG direction field that circles the sphere UV centre, B = full strength."""
    image = Image.new("RGB", (256, 256))
    pixels = image.load()
    for y in range(256):
        for x in range(256):
            u = (x + 0.5) / 128.0 - 1.0
            v = (y + 0.5) / 128.0 - 1.0
            dx, dy = -v, u
            length = math.hypot(dx, dy)
            if length < 1.0e-6:
                dx, dy, length = 1.0, 0.0, 1.0
            pixels[x, y] = (
                int((dx / length * 0.5 + 0.5) * 255.0),
                int((dy / length * 0.5 + 0.5) * 255.0),
                255,
            )
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_film_thickness() -> bytes:
    """Green ramp 0..1 so iridescence thickness sweeps min -> max across UV."""
    image = Image.new("RGB", (256, 256))
    pixels = image.load()
    for y in range(256):
        for x in range(256):
            value = int((x + 0.5) / 256.0 * 255.0)
            pixels[x, y] = (value, value, value)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_transmission_map() -> bytes:
    """R ramp 0.15..1 with a soft diagonal band, read from the red channel."""
    image = Image.new("RGB", (128, 128))
    pixels = image.load()
    for y in range(128):
        for x in range(128):
            ramp = (x + y + 1) / 256.0
            band = 0.15 * math.sin(ramp * math.pi * 4.0)
            value = int(max(0.15, min(1.0, ramp + band)) * 255.0)
            pixels[x, y] = (value, value, value)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_thickness_map() -> bytes:
    """Green vertical ramp 0.05..1, read from the green channel."""
    image = Image.new("RGB", (128, 128))
    pixels = image.load()
    for y in range(128):
        for x in range(128):
            ramp = (y + 1) / 128.0
            value = int((0.05 + 0.95 * ramp) * 255.0)
            pixels[x, y] = (value, value, value)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_diffuse_transmission_mask() -> bytes:
    """Alpha ramp 0.15..1 with a soft tile pattern, read from the alpha channel."""
    image = Image.new("RGBA", (128, 128))
    pixels = image.load()
    for y in range(128):
        for x in range(128):
            ramp = (x + 1) / 128.0
            tile = 0.2 if (x // 16 + y // 16) % 2 == 0 else 0.0
            alpha = int(max(0.15, min(1.0, ramp * 0.8 + tile)) * 255.0)
            pixels[x, y] = (255, 255, 255, alpha)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_diffuse_transmission_color() -> bytes:
    """Warm/cool colour grid for the diffuse transmission colour map."""
    image = Image.new("RGB", (128, 128))
    pixels = image.load()
    for y in range(128):
        for x in range(128):
            warm = ((x // 32) + (y // 32)) % 2 == 0
            ripple = 0.1 * math.sin((x + y) / 128.0 * math.pi * 4.0)
            if warm:
                color = (1.0, 0.55 + ripple, 0.35)
            else:
                color = (0.4, 0.75 + ripple, 1.0)
            pixels[x, y] = tuple(int(max(0.0, min(1.0, c)) * 255.0) for c in color)
    import io

    buffer = io.BytesIO()
    image.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def make_stress_image(size: int, kind: str) -> bytes:
    """Deterministic texture at the sizes the async-load fixture needs.

    Decode time and mip volume scale with pixel count, so the stress asset
    carries real 2048px/1024px images. The pattern stays smooth to keep the
    PNG on disk from dwarfing the geometry it travels with.
    """
    palette = {
        "albedo": ((198, 126, 70), (86, 138, 152), (216, 198, 148), (104, 116, 132)),
        "orm": ((212, 96, 40), (228, 162, 220), (204, 132, 20), (240, 74, 190)),
        "normal": ((128, 128, 236), (142, 116, 226), (112, 140, 240), (134, 124, 232)),
    }[kind]

    block = max(4, size // 8)
    coarse = Image.new("RGB", (block, block))
    draw = ImageDraw.Draw(coarse)
    cell = max(1, block // 4)
    for ty in range(4):
        for tx in range(4):
            draw.rectangle(
                (tx * cell, ty * cell, (tx + 1) * cell - 1, (ty + 1) * cell - 1),
                fill=palette[(tx * 3 + ty * 5) % len(palette)],
            )
    image = coarse.resize((size, size), Image.BICUBIC)

    draw = ImageDraw.Draw(image)
    step = max(8, size // 24)
    for index, offset in enumerate(range(0, size, step)):
        draw.line((offset, 0, offset, size), fill=palette[index % len(palette)], width=3)
        draw.line((0, offset, size, offset), fill=palette[(index + 2) % len(palette)], width=3)
    radius = step // 3
    for row, ry in enumerate(range(2 * step, size, step * 3)):
        for column, rx in enumerate(range(2 * step, size, step * 3)):
            draw.ellipse(
                (rx - radius, ry - radius, rx + radius, ry + radius),
                fill=palette[(row + column) % len(palette)],
            )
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


def skinned_column(
    center_x: float,
    height: float,
    joint_heights: list[float],
    base_radius: float = 0.26,
    segments: int = 16,
    rings_per_joint: int = 6,
):
    """Capped cylinder tapered along +Y with two-influence smooth skin weights.

    Positions are authored in skin bind space (the mesh node stays at identity),
    so the bind pose is identical with and without the GPU skinning path.
    """
    rings = (len(joint_heights) - 1) * rings_per_joint
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []
    joints: list[tuple[int, int, int, int]] = []
    weights: list[tuple[int, int, int, int]] = []
    indices: list[int] = []

    def influences(y: float) -> tuple[tuple[int, int, int, int], tuple[int, int, int, int]]:
        for index in range(len(joint_heights) - 1):
            upper = joint_heights[index + 1]
            if y <= upper or index == len(joint_heights) - 2:
                span = upper - joint_heights[index]
                t = min(max((y - joint_heights[index]) / span, 0.0), 1.0)
                t = t * t * (3.0 - 2.0 * t)
                first = round((1.0 - t) * 255.0)
                return (index, index + 1, 0, 0), (first, 255 - first, 0, 0)
        last = len(joint_heights) - 1
        return (last, 0, 0, 0), (255, 0, 0, 0)

    for ring in range(rings + 1):
        y = height * ring / rings
        radius = base_radius * (1.0 - 0.22 * y / height)
        ring_joints, ring_weights = influences(y)
        for segment in range(segments + 1):
            phi = 2.0 * math.pi * segment / segments
            direction = (math.cos(phi), 0.0, math.sin(phi))
            positions.append(
                (
                    center_x + direction[0] * radius,
                    y,
                    direction[2] * radius,
                )
            )
            normals.append(direction)
            uvs.append((segment / segments, y / height))
            joints.append(ring_joints)
            weights.append(ring_weights)

    stride = segments + 1
    for ring in range(rings):
        for segment in range(segments):
            a = ring * stride + segment
            b = a + 1
            c = a + stride
            d = c + 1
            indices.extend((a, c, b, b, c, d))

    for cap in (0, 1):
        y = 0.0 if cap == 0 else height
        normal = (0.0, -1.0 if cap == 0 else 1.0, 0.0)
        cap_joints, cap_weights = influences(y)
        center = len(positions)
        positions.append((center_x, y, 0.0))
        normals.append(normal)
        uvs.append((0.5, 0.5))
        joints.append(cap_joints)
        weights.append(cap_weights)
        first_ring_vertex = len(positions)
        for segment in range(segments + 1):
            phi = 2.0 * math.pi * segment / segments
            positions.append(
                (
                    center_x + math.cos(phi) * base_radius * (1.0 - 0.22 * cap),
                    y,
                    math.sin(phi) * base_radius * (1.0 - 0.22 * cap),
                )
            )
            normals.append(normal)
            uvs.append((0.5 + 0.5 * math.cos(phi), 0.5 + 0.5 * math.sin(phi)))
            joints.append(cap_joints)
            weights.append(cap_weights)
        for segment in range(segments):
            a = first_ring_vertex + segment
            b = a + 1
            if cap == 0:
                indices.extend((center, a, b))
            else:
                indices.extend((center, b, a))

    return positions, normals, uvs, indices, joints, weights


def morph_delta_accessor(
    builder: GltfBuilder,
    rows,
    *,
    type_name: str = "VEC3",
    count: int | None = None,
    component_type: int = COMPONENT_FLOAT,
    normalized: bool = False,
) -> int:
    """One accessor of morph deltas. `count` may disagree with `len(rows)` to
    build the malformed-accessor cases the importer has to reject."""
    components = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[type_name]
    pack = "<" + ("f" if component_type == COMPONENT_FLOAT else "B") * components
    data = b"".join(
        struct.pack(
            pack, *[(float(v) if component_type == COMPONENT_FLOAT else int(v)) for v in row]
        )
        for row in rows
    )
    view = builder.add_view(data, TARGET_ARRAY_BUFFER)
    return builder.add_accessor(
        view,
        component_type,
        len(rows) if count is None else count,
        type_name,
        normalized=normalized,
    )


def build_skinning_showcase() -> None:
    """M3-02 fixture: two independently skinned columns bend outward at t=1.5,
    one carries a non-skinned marker on its terminal joint, and the static
    ground/pillar dominate the animated bounds so framing is pose-independent."""
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Matte ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.32, 0.35, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.92,
            },
        }
    )
    teal = builder.add_material(
        {
            "name": "Teal skin",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.12, 0.48, 0.55, 1.0],
                "metallicFactor": 0.05,
                "roughnessFactor": 0.42,
            },
        }
    )
    copper = builder.add_material(
        {
            "name": "Copper skin",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.72, 0.36, 0.16, 1.0],
                "metallicFactor": 0.1,
                "roughnessFactor": 0.38,
            },
        }
    )
    stone = builder.add_material(
        {
            "name": "Stone pillar",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.57, 0.6, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
        }
    )
    marker = builder.add_material(
        {
            "name": "Joint marker",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.95, 0.55, 0.18, 1.0],
                "metallicFactor": 0.1,
                "roughnessFactor": 0.35,
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(3.6, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    box_positions, box_normals, box_uvs, box_indices = box(0.45)
    pillar_mesh = builder.add_mesh(
        "Stone pillar", box_positions, box_normals, box_uvs, box_indices, stone
    )
    marker_positions, marker_normals, marker_uvs, marker_indices = uv_sphere(
        0.1, segments=16, rings=8
    )
    marker_mesh = builder.add_mesh(
        "Joint marker", marker_positions, marker_normals, marker_uvs, marker_indices, marker
    )

    joint_heights = [0.0, 0.9, 1.8, 2.7]
    height = joint_heights[-1]
    columns = [(-1.6, "Teal", teal), (1.6, "Copper", copper)]
    column_data = []
    for center_x, name, material in columns:
        positions, normals, uvs, indices, joints, weights = skinned_column(
            center_x, height, joint_heights
        )
        mesh = builder.add_mesh(
            f"{name} column",
            positions,
            normals,
            uvs,
            indices,
            material,
            joint_sets=[joints],
            weight_sets=[weights],
        )
        root = builder.add_node(f"{name} root joint", translation=(center_x, 0.0, 0.0))
        chain = [root]
        for joint_index in range(1, len(joint_heights)):
            parent = builder.nodes[chain[-1]]
            parent["children"] = [len(builder.nodes)]
            chain.append(builder.add_node(
                f"{name} joint {joint_index}",
                translation=(0.0, joint_heights[joint_index] - joint_heights[joint_index - 1], 0.0),
            ))
        inverse_binds = []
        for joint_index in range(len(joint_heights)):
            inverse_binds.append(
                [
                    1.0, 0.0, 0.0, 0.0,
                    0.0, 1.0, 0.0, 0.0,
                    0.0, 0.0, 1.0, 0.0,
                    -center_x, -joint_heights[joint_index], 0.0, 1.0,
                ]
            )
        skin = builder.add_skin(chain, inverse_binds)
        mesh_node = builder.add_node(f"{name} skinned mesh", mesh=mesh, skin=skin)
        column_data.append((chain, mesh_node))

    marker_node = builder.add_node(
        "Joint marker", mesh=marker_mesh, translation=(0.0, 0.22, 0.0)
    )
    builder.nodes[column_data[0][0][-1]]["children"] = [marker_node]

    roots: list[int] = [builder.add_node("Ground", mesh=ground_mesh)]
    roots.append(
        builder.add_node(
            "Pillar",
            mesh=pillar_mesh,
            translation=(2.7, 1.6, -2.7),
            scale=(0.15, 3.2, 0.15),
        )
    )
    for chain, mesh_node in column_data:
        roots.append(chain[0])
        roots.append(mesh_node)

    directional_direction = (0.4, -1.0, 0.35)
    sun_node = builder.add_node("Sun node", rotation=quat_from_direction(directional_direction))
    warm_node = builder.add_node("Warm lamp")
    roots.extend((sun_node, warm_node))
    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.95, 0.88], "intensity": 1.6},
        {
            "name": "Warm lamp",
            "type": "point",
            "color": [1.0, 0.6, 0.25],
            "intensity": 24.0,
            "range": 8.0,
        },
    ]
    add_punctual_lights(
        builder,
        definitions,
        [
            (0, sun_node, None, directional_direction),
            (1, warm_node, (0.0, 2.3, 0.9), None),
        ],
    )

    def rotation_z(degrees: float) -> tuple[float, float, float, float]:
        half = math.radians(degrees) * 0.5
        return (0.0, 0.0, math.sin(half), math.cos(half))

    times = [0.0, 0.75, 1.5, 2.25, 3.0]
    angles = [
        [0.0, 8.0, 24.0, 8.0, 0.0],
        [0.0, 10.0, 28.0, 10.0, 0.0],
        [0.0, 12.0, 32.0, 12.0, 0.0],
        [-0.0, -6.0, -20.0, -6.0, -0.0],
        [-0.0, -8.0, -24.0, -8.0, -0.0],
        [-0.0, -10.0, -28.0, -10.0, -0.0],
    ]
    tracks = []
    for column_index, (chain, _) in enumerate(column_data):
        for joint_index in range(1, len(chain)):
            degrees = angles[column_index * 3 + joint_index - 1]
            tracks.append(
                {
                    "node": chain[joint_index],
                    "path": "rotation",
                    "times": times,
                    "values": [rotation_z(degree) for degree in degrees],
                }
            )
    builder.add_animation("showcase", tracks)

    document = builder.document(roots, "mr test asset generator")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "skinning_showcase.glb")


def build_morph_showcase() -> None:
    """M3-03 fixture: one base sphere is reused by morph objects covering the 16,
    32 and 48 byte delta layouts, a skinned column morphs on top of its palette,
    and one mesh carries a malformed target that has to be dropped while keeping
    its slot. The single weights clip is all-zero at t=0, drives exactly one
    target to full at t=1.5 and a normalized multi-target blend at t=2.25; the
    static ground and pillars dominate the conservative bounds, so every pose
    frames identically and pixel diffs stay on the deformed bodies."""
    builder = GltfBuilder()

    def add_surface(name, color, roughness, metallic=0.0):
        return builder.add_material(
            {
                "name": name,
                "pbrMetallicRoughness": {
                    "baseColorFactor": [*color, 1.0],
                    "metallicFactor": metallic,
                    "roughnessFactor": roughness,
                },
            }
        )

    ground = add_surface("Matte ground", (0.3, 0.32, 0.35), 0.92)
    pillar = add_surface("Stone pillar", (0.55, 0.57, 0.6), 0.7)
    clay = add_surface("Clay squash", (0.75, 0.35, 0.28), 0.55)
    jade = add_surface("Jade bulge", (0.18, 0.55, 0.42), 0.5)
    chalk = add_surface("Chalk lobes", (0.86, 0.86, 0.78), 0.65)
    copper = add_surface("Copper blend", (0.78, 0.42, 0.16), 0.4, 0.35)
    slate = add_surface("Slate fallback", (0.35, 0.4, 0.52), 0.45)
    teal = add_surface("Teal column", (0.12, 0.48, 0.55), 0.42, 0.05)

    def dot(a, b):
        return sum(x * y for x, y in zip(a, b))

    def normalize(vector):
        length = math.sqrt(dot(vector, vector))
        return tuple(component / length for component in vector) if length > 1.0e-9 else (0.0, 0.0, 0.0)

    radius = 0.55
    segments, rings = 24, 16
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        radius, segments=segments, rings=rings
    )
    sphere_tangents = uv_sphere_tangents(segments, rings)

    def scale_target(scale, *, normal=True):
        """Anisotropic radial scale. The normal delta is the inverse-transpose
        direction minus the base, so lit shading follows the squash."""
        positions = [
            (point[0] * (scale[0] - 1.0), point[1] * (scale[1] - 1.0), point[2] * (scale[2] - 1.0))
            for point in sphere_positions
        ]
        target = {"POSITION": morph_delta_accessor(builder, positions)}
        if normal:
            deltas = []
            for base in sphere_normals:
                tilted = normalize(
                    (base[0] / scale[0], base[1] / scale[1], base[2] / scale[2])
                )
                deltas.append(
                    (tilted[0] - base[0], tilted[1] - base[1], tilted[2] - base[2])
                )
            target["NORMAL"] = morph_delta_accessor(builder, deltas)
        return target

    def lobe_target(direction, sigma, amplitude, *, normal=True, tangent=None):
        """Gaussian bulge around `direction`, pushed out along the local normal.
        The normal follows the meridional gradient of the displacement."""
        unit = normalize(direction)
        positions = []
        normals = []
        tangents = []
        for base in sphere_normals:
            cosine = max(-1.0, min(1.0, dot(unit, base)))
            angle = math.acos(cosine)
            falloff = math.exp(-(angle * angle) / (2.0 * sigma * sigma))
            shift = amplitude * falloff
            positions.append((base[0] * shift, base[1] * shift, base[2] * shift))
            side = normalize(tuple(u - base[i] * cosine for i, u in enumerate(unit)))
            slope = -amplitude * falloff * angle / (sigma * sigma)
            displaced = normalize(
                tuple(
                    radius * base[i] - slope * side[i]
                    for i in range(3)
                )
            )
            normals.append(
                (displaced[0] - base[0], displaced[1] - base[1], displaced[2] - base[2])
            )
            if tangent is not None:
                strength = tangent * falloff
                tangents.append((side[0] * strength, side[1] * strength, side[2] * strength))
        target = {"POSITION": morph_delta_accessor(builder, positions)}
        if normal:
            target["NORMAL"] = morph_delta_accessor(builder, normals)
        if tangent is not None:
            target["TANGENT"] = morph_delta_accessor(builder, tangents)
        return target

    def add_sphere_mesh(name, material, targets):
        mesh = builder.add_mesh(
            name,
            sphere_positions,
            sphere_normals,
            sphere_uvs,
            sphere_indices,
            material,
            tangents=sphere_tangents,
        )
        builder.meshes[mesh]["primitives"][0]["targets"] = targets
        builder.meshes[mesh]["weights"] = [0.0] * len(targets)
        return mesh

    squash_mesh = add_sphere_mesh(
        "Squash stretch",
        clay,
        [scale_target((1.45, 0.55, 1.45), normal=False), scale_target((0.62, 1.75, 0.62), normal=False)],
    )
    bulge_mesh = add_sphere_mesh(
        "Bulge flatten",
        jade,
        [scale_target((1.5, 0.7, 1.5)), scale_target((0.75, 1.4, 0.75))],
    )
    lobe_mesh = add_sphere_mesh(
        "Four lobes",
        chalk,
        [
            lobe_target(direction, 0.55, 0.32, tangent=0.18)
            for direction in ((1.0, 0.25, 0.0), (-1.0, 0.25, 0.0), (0.0, 0.25, 1.0), (0.0, 0.25, -1.0))
        ],
    )
    blend_mesh = add_sphere_mesh(
        "Blend set",
        copper,
        [
            scale_target((1.6, 0.5, 1.6)),
            scale_target((0.55, 1.8, 0.55)),
            lobe_target((0.0, 1.0, 0.35), 0.6, 0.3),
            lobe_target((0.35, -1.0, 0.0), 0.6, 0.26),
        ],
    )
    fallback_mesh = add_sphere_mesh(
        "Dropped first target",
        slate,
        [
            {
                # Two rows for a 425 vertex primitive: the whole target is dropped,
                # but its slot survives, so weights[0] must never move the mesh.
                "POSITION": morph_delta_accessor(builder, [(0.0, 0.5, 0.0), (0.5, 0.0, 0.5)], count=2),
                "NORMAL": morph_delta_accessor(builder, [(0.0, 1.0, 0.0)] * len(sphere_positions)),
            },
            scale_target((0.8, 1.5, 0.8)),
        ],
    )

    joint_heights = [0.0, 0.6, 1.2]
    column_height = joint_heights[-1]
    column_positions, column_normals, column_uvs, column_indices, column_joints, column_weights = (
        skinned_column(0.0, column_height, joint_heights)
    )
    bulge_amplitude = 0.26

    def column_target():
        positions = []
        normals = []
        for point, base in zip(column_positions, column_normals):
            angle = math.pi * point[1] / column_height
            bulge = bulge_amplitude * math.sin(angle) ** 2
            slope = bulge_amplitude * (math.pi / column_height) * math.sin(2.0 * angle)
            positions.append((base[0] * bulge, 0.0, base[2] * bulge))
            if abs(base[1]) > 0.9:
                normals.append((0.0, 0.0, 0.0))
            else:
                tilted = normalize((base[0], -2.0 * slope * base[0] * base[2], base[2]))
                normals.append(
                    (tilted[0] - base[0], tilted[1] - base[1], tilted[2] - base[2])
                )
        return {
            "POSITION": morph_delta_accessor(builder, positions),
            "NORMAL": morph_delta_accessor(builder, normals),
        }

    column_mesh = builder.add_mesh(
        "Morphing column",
        column_positions,
        column_normals,
        column_uvs,
        column_indices,
        teal,
        joint_sets=[column_joints],
        weight_sets=[column_weights],
    )
    builder.meshes[column_mesh]["primitives"][0]["targets"] = [column_target()]
    builder.meshes[column_mesh]["weights"] = [0.0]

    root_positions, root_normals, root_uvs, root_indices = ground_plane(3.6, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", root_positions, root_normals, root_uvs, root_indices, ground
    )
    box_positions, box_normals, box_uvs, box_indices = box(0.45)
    pillar_mesh = builder.add_mesh(
        "Stone pillar", box_positions, box_normals, box_uvs, box_indices, pillar
    )

    row = [-2.3, -1.15, 0.0, 1.15, 2.3]
    squash_node = builder.add_node("Squash node", mesh=squash_mesh, translation=(row[0], 0.62, 1.35))
    bulge_node = builder.add_node("Bulge node", mesh=bulge_mesh, translation=(row[1], 0.62, 1.55))
    lobe_node = builder.add_node("Lobe node", mesh=lobe_mesh, translation=(row[2], 0.62, 1.7))
    blend_node = builder.add_node("Blend node", mesh=blend_mesh, translation=(row[3], 0.62, 1.55))
    fallback_node = builder.add_node(
        "Dropped target node", mesh=fallback_mesh, translation=(row[4], 0.62, 1.35)
    )

    root = builder.add_node("Column root joint")
    chain = [root]
    for joint_index in range(1, len(joint_heights)):
        builder.nodes[chain[-1]]["children"] = [len(builder.nodes)]
        chain.append(
            builder.add_node(
                f"Column joint {joint_index}",
                translation=(0.0, joint_heights[joint_index] - joint_heights[joint_index - 1], 0.0),
            )
        )
    inverse_binds = [
        [
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, -joint_heights[joint_index], 0.0, 1.0,
        ]
        for joint_index in range(len(joint_heights))
    ]
    column_skin = builder.add_skin(chain, inverse_binds)
    column_node = builder.add_node("Morphing column mesh", mesh=column_mesh, skin=column_skin)

    roots = [builder.add_node("Ground", mesh=ground_mesh)]
    for center_x in (-2.9, 2.9):
        roots.append(
            builder.add_node(
                f"Pillar {center_x}",
                mesh=pillar_mesh,
                translation=(center_x, 1.6, -2.6),
                scale=(0.15, 3.2, 0.15),
            )
        )
    roots.extend(
        [squash_node, bulge_node, lobe_node, blend_node, fallback_node, chain[0], column_node]
    )

    directional_direction = (0.4, -1.0, 0.35)
    sun_node = builder.add_node("Sun node", rotation=quat_from_direction(directional_direction))
    warm_node = builder.add_node("Warm lamp")
    roots.extend((sun_node, warm_node))
    add_punctual_lights(
        builder,
        [
            {"name": "Key sun", "type": "directional", "color": [1.0, 0.95, 0.88], "intensity": 1.6},
            {
                "name": "Warm lamp",
                "type": "point",
                "color": [1.0, 0.6, 0.25],
                "intensity": 24.0,
                "range": 8.0,
            },
        ],
        [
            (0, sun_node, None, directional_direction),
            (1, warm_node, (0.0, 2.3, 0.4), None),
        ],
    )

    def rotation_z(degrees: float):
        half = math.radians(degrees) * 0.5
        return (0.0, 0.0, math.sin(half), math.cos(half))

    times = [0.0, 0.75, 1.5, 2.25, 3.0]
    weight_tracks = [
        (squash_node, [[0.0, 0.0], [0.4, 0.0], [0.0, 0.0], [0.0, 0.6], [0.0, 0.0]]),
        (bulge_node, [[0.0, 0.0], [0.0, 0.35], [0.0, 0.0], [0.5, 0.0], [0.0, 0.0]]),
        (
            lobe_node,
            [
                [0.0, 0.0, 0.0, 0.0],
                [0.5, 0.0, 0.0, 0.0],
                [0.0, 0.0, 0.0, 0.0],
                [0.6, 0.35, 0.2, 0.75],
                [0.0, 0.0, 0.0, 0.0],
            ],
        ),
        (
            blend_node,
            [
                [0.0, 0.0, 0.0, 0.0],
                [0.2, 0.0, 0.0, 0.0],
                [1.0, 0.0, 0.0, 0.0],
                [0.3, 0.7, 0.4, 0.5],
                [0.0, 0.0, 0.0, 0.0],
            ],
        ),
        (fallback_node, [[0.0, 0.0], [0.0, 0.0], [0.0, 0.0], [1.0, 0.0], [0.0, 0.0]]),
        (column_node, [[0.0], [0.0], [0.0], [0.5], [0.0]]),
    ]
    tracks = [
        {
            "node": node,
            "path": "weights",
            "times": times,
            "values": [weight for key in keys for weight in key],
            "weight_targets": len(keys[0]),
        }
        for node, keys in weight_tracks
    ]
    column_angles = [[0.0, 7.0, 15.0, 7.0, 0.0], [0.0, -5.0, -12.0, -5.0, 0.0]]
    for joint_index, angles in enumerate(column_angles, start=1):
        tracks.append(
            {
                "node": chain[joint_index],
                "path": "rotation",
                "times": times,
                "values": [rotation_z(angle) for angle in angles],
            }
        )
    builder.add_animation("showcase", tracks)

    document = builder.document(roots, "mr test asset generator")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "morph_showcase.glb")


def build_animation_showcase() -> None:
    """M3-01 fixture: every clip starts at the node defaults, and the static
    ground plus the pillar dominate the animated extents so the t=0 pose uses
    the same camera and shadow fit as --no-animation."""
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Matte ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.32, 0.35, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    orbit = builder.add_material(
        {
            "name": "Orbit cube",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.16, 0.55, 0.62, 1.0],
                "metallicFactor": 0.1,
                "roughnessFactor": 0.35,
            },
        }
    )
    bounce = builder.add_material(
        {
            "name": "Bounce sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.85, 0.42, 0.12, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
        }
    )
    step = builder.add_material(
        {
            "name": "Step box",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.48, 0.3, 0.75, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.45,
            },
        }
    )
    slab = builder.add_material(
        {
            "name": "Tilt slab",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.7, 0.72, 0.66, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.5,
            },
        }
    )
    marker = builder.add_material(
        {
            "name": "Warm marker",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.0, 0.0, 0.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 1.0,
            },
            "emissiveFactor": [4.0, 2.2, 0.8],
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(6.0, 3.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    box_positions, box_normals, box_uvs, box_indices = box(0.45)
    cube_mesh = builder.add_mesh(
        "Cube", box_positions, box_normals, box_uvs, box_indices, orbit
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(0.5, segments=40, rings=20)
    sphere_mesh = builder.add_mesh(
        "Sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, bounce
    )
    step_mesh = builder.add_mesh(
        "Step box", box_positions, box_normals, box_uvs, box_indices, step
    )
    slab_mesh = builder.add_mesh(
        "Tilt slab", box_positions, box_normals, box_uvs, box_indices, slab
    )
    marker_positions, marker_normals, marker_uvs, marker_indices = uv_sphere(0.1, segments=16, rings=8)
    marker_mesh = builder.add_mesh(
        "Marker", marker_positions, marker_normals, marker_uvs, marker_indices, marker
    )

    def rotation_y(degrees: float) -> tuple[float, float, float, float]:
        half = math.radians(degrees) * 0.5
        return (0.0, math.sin(half), 0.0, math.cos(half))

    def rotation_z(degrees: float) -> tuple[float, float, float, float]:
        half = math.radians(degrees) * 0.5
        return (0.0, 0.0, math.sin(half), math.cos(half))

    bounce_base = (0.0, 0.55, 0.0)
    warm_base = (-1.4, 1.8, 0.8)
    warm_offset = (-0.7, 2.2, 1.3)
    directional_direction = (0.4, -1.0, 0.35)

    roots: list[int] = [builder.add_node("Ground", mesh=ground_mesh)]
    roots.append(
        builder.add_node(
            "Pillar",
            mesh=cube_mesh,
            translation=(3.6, 1.6, -3.6),
            scale=(0.15, 3.2, 0.15),
        )
    )

    orbit_pivot = builder.add_node("Orbit pivot", translation=(0.0, 0.5, 0.0), children=[])
    orbit_cube = builder.add_node(
        "Orbit cube",
        mesh=cube_mesh,
        translation=(1.8, 0.0, 0.0),
        scale=(0.55, 0.55, 0.55),
    )
    builder.nodes[orbit_pivot]["children"] = [orbit_cube]
    roots.append(orbit_pivot)

    bounce_node = builder.add_node("Bounce sphere", mesh=sphere_mesh, translation=bounce_base)
    step_node = builder.add_node(
        "Step box", mesh=step_mesh, translation=(-2.2, 0.8, -1.2)
    )
    tilt_node = builder.add_node(
        "Tilt slab",
        mesh=slab_mesh,
        translation=(2.3, 0.6, -1.5),
        scale=(0.9, 0.25, 0.6),
    )
    warm_node = builder.add_node("Warm marker", mesh=marker_mesh, translation=warm_base)
    sun_node = builder.add_node("Sun node", rotation=quat_from_direction(directional_direction))
    roots.extend((bounce_node, step_node, tilt_node, warm_node, sun_node))

    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.95, 0.88], "intensity": 1.6},
        {
            "name": "Animated warm",
            "type": "point",
            "color": [1.0, 0.6, 0.25],
            "intensity": 24.0,
            "range": 8.0,
        },
    ]
    add_punctual_lights(
        builder,
        definitions,
        [
            (0, sun_node, None, directional_direction),
            (1, warm_node, warm_base, None),
        ],
    )

    bounce_times = [0.0, 1.5, 3.0, 4.5, 6.0]
    bounce_heights = [0.55, 2.3, 0.55, 1.4, 0.55]
    bounce_rising = 2.3333
    bounce_falling = -2.3333
    bounce_tangents = [
        ((0.0, 0.0, 0.0), (0.0, bounce_rising, 0.0)),
        ((0.0, 0.0, 0.0), (0.0, 0.0, 0.0)),
        ((0.0, bounce_falling, 0.0), (0.0, 1.1333, 0.0)),
        ((0.0, 0.0, 0.0), (0.0, 0.0, 0.0)),
        ((0.0, -1.1333, 0.0), (0.0, 0.0, 0.0)),
    ]
    bounce_values = []
    for height, (in_tangent, out_tangent) in zip(bounce_heights, bounce_tangents):
        bounce_values.extend((in_tangent, (0.0, height, 0.0), out_tangent))

    builder.add_animation(
        "showcase",
        [
            {
                "node": orbit_pivot,
                "path": "rotation",
                "times": [0.0, 1.5, 3.0, 4.5, 6.0],
                "values": [
                    rotation_y(0.0),
                    rotation_y(90.0),
                    rotation_y(180.0),
                    rotation_y(270.0),
                    rotation_y(360.0),
                ],
            },
            {
                "node": bounce_node,
                "path": "translation",
                "times": bounce_times,
                "values": bounce_values,
                "interpolation": "CUBICSPLINE",
            },
            {
                "node": step_node,
                "path": "scale",
                "times": [0.0, 1.5, 3.0, 4.5, 6.0],
                "values": [
                    (1.0, 1.0, 1.0),
                    (1.6, 1.6, 1.6),
                    (1.0, 1.0, 1.0),
                    (0.65, 0.65, 0.65),
                    (1.0, 1.0, 1.0),
                ],
                "interpolation": "STEP",
            },
            {
                "node": tilt_node,
                "path": "rotation",
                "times": [0.0, 3.0, 6.0],
                "values": [rotation_z(0.0), rotation_z(25.0), rotation_z(0.0)],
            },
            {
                "node": warm_node,
                "path": "translation",
                "times": [0.0, 3.0, 6.0],
                "values": [warm_base, warm_offset, warm_base],
            },
        ],
    )
    builder.add_animation(
        "idle",
        [
            {
                "node": orbit_pivot,
                "path": "rotation",
                "times": [0.0, 1.5, 3.0],
                "values": [rotation_y(0.0), rotation_y(45.0), rotation_y(0.0)],
            },
            {
                "node": bounce_node,
                "path": "scale",
                "times": [0.0, 1.5, 3.0],
                "values": [(1.0, 1.0, 1.0), (1.08, 1.08, 1.08), (1.0, 1.0, 1.0)],
            },
            {
                "node": warm_node,
                "path": "translation",
                "times": [0.0, 1.5, 3.0],
                "values": [
                    warm_base,
                    (-1.1, 1.95, 1.0),
                    warm_base,
                ],
            },
        ],
    )

    document = builder.document(roots, "mr test asset generator")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "animation_showcase.glb")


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


LOD_CHAIN_COUNT = 12
LOD_CHAIN_RADIUS = 0.9
LOD_CHAIN_FIRST_Z = -1.9
LOD_CHAIN_SPACING = 2.0
LOD_LEVEL_TESSELLATION = ((48, 24), (24, 12), (12, 6))
LOD_DEFAULT_COVERAGE_CHAIN = 4
# Authored bounds for every chain except LOD_DEFAULT_COVERAGE_CHAIN, which falls
# back to asset::kLodDefaultCoverage. lod::sphereFromBounds reaches the corners of
# the level-0 AABB, so the twelve chains span coverage 0.171 down to 0.085 at the
# auto-framed orbit distance; these three bounds cut that band into three chains
# at LOD0, two at LOD1, four at LOD2 and three dropped, which is the distribution
# out/m3-09-verify.sh asserts zoom by zoom.
LOD_SHOWCASE_COVERAGE = (0.147, 0.12, 0.0985)


def lod_chain_position(index: int) -> tuple[float, float, float]:
    return (0.0, LOD_CHAIN_RADIUS, LOD_CHAIN_FIRST_Z - LOD_CHAIN_SPACING * index)


def add_lod_chain(
    builder: GltfBuilder,
    name: str,
    position: tuple[float, float, float],
    meshes: list[int],
    coverage: tuple[float, ...] | None,
) -> int:
    """Add one chain root plus its level nodes, all at the same position.

    The levels are co-located on purpose: the scene bounds, and with them the
    auto-framed camera, then cannot depend on how many levels an asset declares,
    which is what lets the LOD0 twin render byte-identically to --no-lod. Returns
    the root node index, which is the only id an animation channel can target.
    """
    first = len(builder.nodes)
    root = builder.add_node(
        f"{name} LOD0",
        mesh=meshes[0],
        translation=position,
        extras=None if coverage is None else {"MSFT_screencoverage": list(coverage)},
        extensions={"MSFT_lod": {"ids": list(range(first + 1, first + len(meshes)))}},
    )
    for level, mesh in enumerate(meshes[1:], start=1):
        builder.add_node(f"{name} LOD{level}", mesh=mesh)
    return root


def build_lod_showcase() -> None:
    """M3-09 asset: twelve node-level MSFT_lod chains receding along -Z.

    Chain 0 masks, chain 1 blends, chain 2 is double sided, chain 3 turns under a
    node animation, chain 4 carries no extras.MSFT_screencoverage and so uses the
    built-in ladder, and chains 5-11 share one opaque material. Every chain holds
    the same sphere at (48, 24), (24, 12) and (12, 6) segments, so choosing a level
    costs 2304, 576 or 144 triangles.
    """
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    albedo = builder.add_texture(builder.add_image(make_albedo(), "lod albedo"), repeat)
    mask = builder.add_texture(builder.add_image(make_alpha(), "lod mask"), repeat)
    ground = builder.add_texture(builder.add_image(make_ground_albedo(), "lod ground"), repeat)

    def sphere_material(
        name: str,
        *,
        texture: int | None = None,
        color: tuple[float, float, float, float] = (0.82, 0.82, 0.82, 1.0),
        roughness: float = 0.55,
        metallic: float = 0.05,
        alpha_mode: str | None = None,
        alpha_cutoff: float | None = None,
        double_sided: bool = False,
    ) -> int:
        pbr: dict = {
            "baseColorFactor": list(color),
            "metallicFactor": metallic,
            "roughnessFactor": roughness,
        }
        if texture is not None:
            pbr["baseColorTexture"] = {"index": texture}
        entry: dict = {"name": name, "pbrMetallicRoughness": pbr}
        if alpha_mode is not None:
            entry["alphaMode"] = alpha_mode
        if alpha_cutoff is not None:
            entry["alphaCutoff"] = alpha_cutoff
        if double_sided:
            entry["doubleSided"] = True
        return builder.add_material(entry)

    masked = sphere_material(
        "Lod masked sphere",
        texture=mask,
        color=(0.96, 0.9, 0.82, 1.0),
        alpha_mode="MASK",
        alpha_cutoff=0.5,
    )
    blended = sphere_material(
        "Lod blended sphere",
        color=(0.22, 0.48, 0.92, 0.38),
        roughness=0.2,
        alpha_mode="BLEND",
        double_sided=True,
    )
    two_sided = sphere_material(
        "Lod double sided sphere", color=(0.86, 0.32, 0.24, 1.0), double_sided=True
    )
    turning = sphere_material(
        "Lod turning sphere", texture=albedo, color=(0.9, 0.88, 0.82, 1.0)
    )
    defaulted = sphere_material(
        "Lod default coverage sphere", color=(0.95, 0.72, 0.2, 1.0), roughness=0.35
    )
    opaque = sphere_material("Lod opaque sphere", texture=albedo, color=(0.8, 0.84, 0.88, 1.0))
    ground_material = sphere_material(
        "Lod ground", texture=ground, color=(0.9, 0.9, 0.9, 1.0), roughness=0.85, metallic=0.0
    )

    chain_materials = [masked, blended, two_sided, turning, defaulted] + [opaque] * 7
    sphere_levels = [
        uv_sphere(LOD_CHAIN_RADIUS, segments=segments, rings=rings)
        for segments, rings in LOD_LEVEL_TESSELLATION
    ]

    def level_meshes(label: str, material: int) -> list[int]:
        return [
            builder.add_mesh(f"{label} LOD{level}", *geometry, material)
            for level, geometry in enumerate(sphere_levels)
        ]

    ground_geometry = ground_rect(-3.0, 3.0, -25.5, 0.5)
    ground_mesh = builder.add_mesh("Lod ground", *ground_geometry, ground_material)
    roots: list[int] = [builder.add_node("Ground", mesh=ground_mesh)]

    chain_roots: list[int] = []
    for index in range(LOD_CHAIN_COUNT):
        label = f"Chain {index}"
        meshes = level_meshes(label, chain_materials[index])
        coverage = None if index == LOD_DEFAULT_COVERAGE_CHAIN else LOD_SHOWCASE_COVERAGE
        root = add_lod_chain(builder, label, lod_chain_position(index), meshes, coverage)
        chain_roots.append(root)
        roots.append(root)

    def rotation_y(degrees: float) -> tuple[float, float, float, float]:
        half = math.radians(degrees) * 0.5
        return (0.0, math.sin(half), 0.0, math.cos(half))

    builder.add_animation(
        "lod turntable",
        [
            {
                "node": chain_roots[3],
                "path": "rotation",
                "times": [0.0, 1.5, 3.0, 4.5, 6.0],
                "values": [rotation_y(angle) for angle in (0.0, 90.0, 180.0, 270.0, 360.0)],
            }
        ],
    )

    document = builder.document(roots, "mr MSFT_lod showcase")
    document["extensionsUsed"] = ["MSFT_lod"]
    document["extensionsRequired"] = ["MSFT_lod"]
    write_glb(document, bytes(builder.binary), MODEL_DIR / "lod_showcase.glb")

    # LOD0 twin: the same nodes, meshes and clip with MSFT_lod removed entirely.
    # The level nodes stay in the array, unreferenced, so every node index and
    # animation channel keeps its number; nothing reaches them and the viewer has
    # no chains to select for, which is the state --no-lod reproduces byte for byte.
    twin = copy.deepcopy(document)
    twin["asset"]["generator"] = "mr MSFT_lod showcase (LOD0 twin)"
    for node in twin["nodes"]:
        node.pop("extensions", None)
        node.pop("extras", None)
    twin.pop("extensionsUsed", None)
    twin.pop("extensionsRequired", None)
    write_glb(twin, bytes(builder.binary), MODEL_DIR / "lod_showcase_lod0.glb")


def build_lod_invalid_fixture() -> None:
    """M3-09 fixture: every MSFT_lod shape the loader must void, as a GLB.

    tests/fixtures/lod_invalid.gltf drives the same rejection rules through
    mr_asset_tests; this file exists so the viewer can prove a voided chain still
    draws its level 0, the scene loads, and the two chains that survive (the control
    and the one capped at asset::kLodMaxLevels) keep selecting by coverage. The
    morph-target case stays in the .gltf: it needs a delta accessor, which these
    builders do not produce.
    """
    builder = GltfBuilder()
    material = builder.add_material(
        {
            "name": "Invalid chain sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.8, 0.75, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.6,
            },
        }
    )
    meshes = [
        builder.add_mesh(f"Invalid LOD{level}", *uv_sphere(0.55, segments=s, rings=r), material)
        for level, (s, r) in enumerate(((24, 12), (12, 6), (8, 4)))
    ]

    def root_position(index: int) -> tuple[float, float, float]:
        return (0.0, 0.55, -1.2 - 1.6 * index)

    def level_node(name: str, mesh: int) -> int:
        # No translation: a claimed member is re-parented onto its chain root, so
        # the identity transform is what co-locates the two.
        return builder.add_node(name, mesh=mesh)

    def chain_root(name: str, slot: int, ids: list[int], coverage=None) -> int:
        return builder.add_node(
            name,
            mesh=meshes[0],
            translation=root_position(slot),
            extras=None if coverage is None else {"MSFT_screencoverage": list(coverage)},
            extensions={"MSFT_lod": {"ids": ids}},
        )

    control_level_1 = level_node("Control level 1", meshes[1])
    control_level_2 = level_node("Control level 2", meshes[2])
    unreachable_level = level_node("Unreachable level", meshes[1])
    nested_level = level_node("Nested level", meshes[1])
    nested_root = builder.add_node(
        "Chain root outside the scene",
        mesh=meshes[0],
        translation=root_position(3),
        extensions={"MSFT_lod": {"ids": [nested_level]}},
    )
    repeated_level = level_node("Repeated level", meshes[1])
    short_level = level_node("Short coverage level", meshes[1])
    bad_number_level = level_node("Bad coverage level", meshes[1])
    wide_level = level_node("Out of range coverage level", meshes[1])
    capped_levels = [
        level_node(f"Capped level {level}", meshes[min(level, 2)]) for level in range(1, 6)
    ]

    # A scene root that also appears as another chain's level: already reachable,
    # so the chain that claims it is voided. It doubles as the skin's joint.
    reachable = builder.add_node(
        "Scene root and claimed level",
        mesh=meshes[0],
        translation=(1.4, 0.55, root_position(2)[2]),
    )
    skin = builder.add_skin(joints=[reachable])
    skinned_level = builder.add_node("Skinned level", mesh=meshes[1], skin=skin)

    control_root = chain_root(
        "Valid control chain", 0, [control_level_1, control_level_2], (0.4, 0.15, 0.05)
    )
    roots = [
        control_root,
        chain_root("Ids out of range", 1, [unreachable_level, 404]),
        chain_root("Level already reachable", 2, [reachable]),
        chain_root("Target is a chain root", 3, [nested_root]),
        chain_root("Repeated id", 4, [repeated_level, repeated_level]),
        chain_root("Coverage too short", 5, [short_level], (0.5,)),
        chain_root("Coverage not a number", 6, [bad_number_level], ("x", 0.2)),
        chain_root("Coverage out of range", 7, [wide_level], (0.5, 2.0)),
        chain_root("Six declared levels", 8, capped_levels),
        chain_root("Level is skinned", 9, [skinned_level]),
        reachable,
    ]
    document = builder.document(roots, "mr MSFT_lod rejection fixture")
    document["extensionsUsed"] = ["MSFT_lod"]
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "lod_invalid.glb")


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


def build_load_stress() -> None:
    """M3-04 fixture: ~200k vertices plus five large images, which together
    exceed 100 MiB of GPU uploads and a decode long enough to span frames.
    Several images fill both a colour and a data slot; that is legal glTF and
    is what makes the renderer build two views and upload two mip chains per
    image. The look is incidental, the byte counts are the point."""
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)

    def stress_texture(size: int, kind: str, name: str) -> int:
        return builder.add_texture(builder.add_image(make_stress_image(size, kind), name), repeat)

    albedo_large = stress_texture(2048, "albedo", "Stress albedo 2048")
    orm_large = stress_texture(2048, "orm", "Stress ORM 2048")
    normal_large = stress_texture(2048, "normal", "Stress normal 2048")
    albedo_small = stress_texture(1024, "albedo", "Stress albedo 1024")
    orm_small = stress_texture(1024, "orm", "Stress ORM 1024")

    field_materials = [
        builder.add_material(
            {
                "name": "Stress field A",
                "pbrMetallicRoughness": {
                    "baseColorTexture": {"index": albedo_large},
                    "metallicRoughnessTexture": {"index": orm_large},
                    "metallicFactor": 1.0,
                    "roughnessFactor": 1.0,
                },
                "normalTexture": {"index": normal_large},
                "occlusionTexture": {"index": orm_large, "strength": 1.0},
            }
        ),
        builder.add_material(
            {
                "name": "Stress field B",
                "pbrMetallicRoughness": {
                    "baseColorTexture": {"index": albedo_large},
                    "metallicRoughnessTexture": {"index": albedo_large},
                    "metallicFactor": 1.0,
                    "roughnessFactor": 1.0,
                },
                "occlusionTexture": {"index": orm_large, "strength": 1.0},
            }
        ),
        builder.add_material(
            {
                "name": "Stress field C",
                "pbrMetallicRoughness": {
                    "baseColorTexture": {"index": normal_large},
                    "metallicRoughnessTexture": {"index": orm_small},
                    "metallicFactor": 1.0,
                    "roughnessFactor": 1.0,
                },
                "normalTexture": {"index": normal_large},
            }
        ),
        builder.add_material(
            {
                "name": "Stress field D",
                "pbrMetallicRoughness": {
                    "baseColorTexture": {"index": albedo_small},
                    "metallicFactor": 0.2,
                    "roughnessFactor": 0.6,
                },
                "occlusionTexture": {"index": albedo_small, "strength": 1.0},
            }
        ),
    ]
    ground_material = builder.add_material(
        {
            "name": "Stress ground",
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": albedo_large},
                "metallicRoughnessTexture": {"index": orm_small},
                "metallicFactor": 0.1,
                "roughnessFactor": 0.9,
            },
        }
    )

    sphere = uv_sphere(0.72, 64, 48)
    crate = box(0.42)
    columns = 8
    units_per_mesh = 16
    spacing = 3.4

    field_meshes = []
    for field in range(len(field_materials)):
        parts = []
        for unit in range(field * units_per_mesh, (field + 1) * units_per_mesh):
            x = (unit % columns - (columns - 1) * 0.5) * spacing
            z = (unit // columns - (columns - 1) * 0.5) * spacing
            parts.append(translate_geometry(sphere, (x, 0.75, z)))
            parts.append(translate_geometry(crate, (x, 1.89, z)))
        positions, normals, uvs, indices = join_geometries(parts)
        field_meshes.append(
            builder.add_mesh(
                f"Stress field {field}",
                positions,
                normals,
                uvs,
                indices,
                field_materials[field],
            )
        )

    positions, normals, uvs, indices = ground_plane(26.0, 13.0)
    ground_mesh = builder.add_mesh("Stress ground", positions, normals, uvs, indices, ground_material)

    roots = [builder.add_node("Ground node", mesh=ground_mesh)]
    roots.extend(
        builder.add_node(f"Stress field node {field}", mesh=mesh)
        for field, mesh in enumerate(field_meshes)
    )
    sun_node = builder.add_node("Stress sun node")
    warm_node = builder.add_node("Stress warm node")
    cool_node = builder.add_node("Stress cool node")
    roots.extend((sun_node, warm_node, cool_node))

    add_punctual_lights(
        builder,
        [
            {
                "name": "Stress sun",
                "type": "directional",
                "color": [1.0, 0.97, 0.92],
                "intensity": 1.5,
            },
            {
                "name": "Stress warm",
                "type": "point",
                "color": [1.0, 0.6, 0.3],
                "intensity": 45.0,
                "range": 16.0,
            },
            {
                "name": "Stress cool",
                "type": "point",
                "color": [0.35, 0.55, 1.0],
                "intensity": 45.0,
                "range": 16.0,
            },
        ],
        [
            (0, sun_node, None, (-0.35, -0.85, 0.4)),
            (1, warm_node, (-8.0, 2.4, 8.0), None),
            (2, cool_node, (8.0, 2.4, -8.0), None),
        ],
    )

    document = builder.document(roots, "mr load stress asset generator")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "load_stress.glb")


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


def build_material_shading_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    albedo = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    checker = builder.add_texture(
        builder.add_image(make_material_checker(), "checker"), repeat
    )

    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.32, 0.35, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
        }
    )
    unlit = builder.add_material(
        {
            "name": "Unlit",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(albedo),
                "baseColorFactor": [1.0, 0.92, 0.82, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.05,
            },
            "emissiveFactor": [0.4, 0.0, 0.0],
            "extensions": {"KHR_materials_unlit": {}},
        }
    )
    air = builder.add_material(
        {
            "name": "Air (ior 1)",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {"KHR_materials_ior": {"ior": 1.0}},
        }
    )
    water = builder.add_material(
        {
            "name": "Water (ior 1.33)",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {"KHR_materials_ior": {"ior": 1.33}},
        }
    )
    diamond = builder.add_material(
        {
            "name": "Diamond (ior 2.42)",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {"KHR_materials_ior": {"ior": 2.42}},
        }
    )
    diffuse_only = builder.add_material(
        {
            "name": "No specular",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {"KHR_materials_specular": {"specularFactor": 0.0}},
        }
    )
    ruby = builder.add_material(
        {
            "name": "Tinted specular",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {
                "KHR_materials_specular": {
                    "specularFactor": 0.8,
                    "specularColorFactor": [1.0, 0.15, 0.1],
                    "specularColorTexture": material_texture_info(
                        checker, {"scale": [4.0, 4.0]}
                    ),
                }
            },
        }
    )
    combined = builder.add_material(
        {
            "name": "Combined",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {
                "KHR_materials_ior": {"ior": 1.8},
                "KHR_materials_specular": {"specularFactor": 0.6},
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(7.5, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.8, segments=40, rings=20
    )

    roots = [builder.add_node("Ground node", mesh=ground_mesh)]
    shaded_materials = (
        ("Plain", plain),
        ("Unlit", unlit),
        ("Air", air),
        ("Water", water),
        ("Diamond", diamond),
        ("Diffuse", diffuse_only),
        ("Ruby", ruby),
        ("Combined", combined),
    )
    for index, (name, material) in enumerate(shaded_materials):
        mesh = builder.add_mesh(
            name, sphere_positions, sphere_normals, sphere_uvs, sphere_indices, material
        )
        roots.append(
            builder.add_node(
                f"{name} node", mesh=mesh, translation=(-5.25 + index * 1.5, 1.0, 0.0)
            )
        )

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.97, 0.92], "intensity": 2.2}],
        [(0, sun_node, None, (0.4, -1.0, 0.3))],
    )

    document = builder.document(roots, "mr material shading showcase")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_unlit",
        "KHR_materials_ior",
        "KHR_materials_specular",
        "KHR_lights_punctual",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_unlit",
        "KHR_materials_ior",
        "KHR_materials_specular",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(
        document,
        bytes(builder.binary),
        MODEL_DIR / "material_shading_showcase.glb",
    )


def build_material_layers_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    albedo = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    checker = builder.add_texture(
        builder.add_image(make_material_checker(), "checker"), repeat
    )
    normal = builder.add_texture(builder.add_image(make_normal(), "normal"), repeat)
    coat_normal_map = builder.add_texture(
        builder.add_image(make_coat_normal(), "coat normal"), repeat
    )
    orm = builder.add_texture(builder.add_image(make_orm(), "orm"), repeat)
    flow = builder.add_texture(
        builder.add_image(make_anisotropy_flow(), "anisotropy flow"), repeat
    )
    film = builder.add_texture(
        builder.add_image(make_film_thickness(), "film thickness"), repeat
    )
    fabric = builder.add_texture(
        builder.add_image(make_ground_albedo(), "fabric weave"), repeat
    )

    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.32, 0.35, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
        }
    )
    clearcoat_gloss = builder.add_material(
        {
            "name": "Clearcoat gloss",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.42, 0.12, 0.10, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.45,
            },
            "extensions": {
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 1.0,
                    "clearcoatRoughnessFactor": 0.05,
                }
            },
        }
    )
    coat_normal = material_texture_info(coat_normal_map)
    clearcoat_rough = builder.add_material(
        {
            "name": "Clearcoat rough",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.42, 0.12, 0.10, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.45,
            },
            "extensions": {
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 1.0,
                    "clearcoatRoughnessFactor": 0.6,
                    "clearcoatNormalTexture": coat_normal,
                }
            },
        }
    )
    sheen = builder.add_material(
        {
            "name": "Sheen",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.12, 0.13, 0.18, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "extensions": {
                "KHR_materials_sheen": {
                    "sheenColorFactor": [0.9, 0.55, 0.35],
                    "sheenRoughnessFactor": 0.35,
                    "sheenColorTexture": material_texture_info(
                        fabric, {"scale": [2.0, 1.0]}
                    ),
                }
            },
        }
    )
    anisotropy = builder.add_material(
        {
            "name": "Anisotropy",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.5, 0.52, 0.58, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.3,
            },
            "extensions": {
                "KHR_materials_anisotropy": {
                    "anisotropyStrength": 0.9,
                    "anisotropyRotation": 0.5,
                    "anisotropyTexture": material_texture_info(flow),
                }
            },
        }
    )
    iridescence = builder.add_material(
        {
            "name": "Iridescence",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.08, 0.08, 0.09, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
            "extensions": {
                "KHR_materials_iridescence": {
                    "iridescenceFactor": 1.0,
                    "iridescenceIor": 1.35,
                    "iridescenceThicknessMinimum": 250.0,
                    "iridescenceThicknessMaximum": 800.0,
                    "iridescenceThicknessTexture": material_texture_info(film),
                }
            },
        }
    )
    coated_fabric = builder.add_material(
        {
            "name": "Coated fabric",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.32, 0.10, 0.12, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.8,
            },
            "extensions": {
                "KHR_materials_sheen": {
                    "sheenColorFactor": [0.8, 0.35, 0.35],
                    "sheenRoughnessFactor": 0.5,
                    "sheenColorTexture": material_texture_info(
                        checker, {"scale": [3.0, 3.0]}
                    ),
                },
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 0.8,
                    "clearcoatRoughnessFactor": 0.35,
                    "clearcoatTexture": material_texture_info(orm),
                },
            },
        }
    )
    full_layered = builder.add_material(
        {
            "name": "Full layered",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.18, 0.20, 0.26, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.4,
            },
            "extensions": {
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 0.7,
                    "clearcoatRoughnessFactor": 0.2,
                    "clearcoatNormalTexture": material_texture_info(
                        coat_normal_map, {"rotation": -0.2}
                    ),
                },
                "KHR_materials_sheen": {
                    "sheenColorFactor": [0.3, 0.5, 0.7],
                    "sheenRoughnessFactor": 0.3,
                },
                "KHR_materials_anisotropy": {
                    "anisotropyStrength": 0.6,
                    "anisotropyRotation": 1.2,
                    "anisotropyTexture": material_texture_info(
                        flow, {"rotation": 0.2}
                    ),
                },
                "KHR_materials_iridescence": {
                    "iridescenceFactor": 0.7,
                    "iridescenceIor": 1.3,
                    "iridescenceThicknessMinimum": 150.0,
                    "iridescenceThicknessMaximum": 520.0,
                    "iridescenceThicknessTexture": material_texture_info(film),
                },
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(7.5, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.8, segments=40, rings=20
    )
    sphere_tangents = uv_sphere_tangents(segments=40, rings=20)

    roots = [builder.add_node("Ground node", mesh=ground_mesh)]
    layered_materials = (
        ("Plain", plain),
        ("Clearcoat gloss", clearcoat_gloss),
        ("Clearcoat rough", clearcoat_rough),
        ("Sheen", sheen),
        ("Anisotropy", anisotropy),
        ("Iridescence", iridescence),
        ("Coated fabric", coated_fabric),
        ("Full layered", full_layered),
    )
    for index, (name, material) in enumerate(layered_materials):
        mesh = builder.add_mesh(
            name,
            sphere_positions,
            sphere_normals,
            sphere_uvs,
            sphere_indices,
            material,
            tangents=sphere_tangents,
        )
        roots.append(
            builder.add_node(
                f"{name} node", mesh=mesh, translation=(-5.25 + index * 1.5, 1.0, 0.0)
            )
        )

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.97, 0.92], "intensity": 2.2}],
        [(0, sun_node, None, (0.4, -1.0, 0.3))],
    )

    document = builder.document(roots, "mr material layers showcase")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_clearcoat",
        "KHR_materials_sheen",
        "KHR_materials_anisotropy",
        "KHR_materials_iridescence",
        "KHR_lights_punctual",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_clearcoat",
        "KHR_materials_sheen",
        "KHR_materials_anisotropy",
        "KHR_materials_iridescence",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(
        document,
        bytes(builder.binary),
        MODEL_DIR / "material_layers_showcase.glb",
    )


def build_material_transmission_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    transmission_map = builder.add_texture(
        builder.add_image(make_transmission_map(), "transmission map"), repeat
    )
    thickness_map = builder.add_texture(
        builder.add_image(make_thickness_map(), "thickness map"), repeat
    )
    normal = builder.add_texture(builder.add_image(make_normal(), "normal"), repeat)

    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.32, 0.35, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    clear_glass = builder.add_material(
        {
            "name": "Clear glass",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.92, 0.96, 0.97, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.05,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {
                    "thicknessFactor": 0.6,
                    "attenuationColor": [0.95, 0.98, 1.0],
                    "attenuationDistance": 5.0,
                },
            },
        }
    )
    frosted_glass = builder.add_material(
        {
            "name": "Frosted glass",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.93, 0.95, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.45,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {"thicknessFactor": 0.5},
            },
        }
    )
    tinted_volume = builder.add_material(
        {
            "name": "Tinted volume",
            "pbrMetallicRoughness": {
                "baseColorFactor": [1.0, 0.92, 0.85, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.1,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {
                    "thicknessFactor": 1.2,
                    "attenuationColor": [0.95, 0.55, 0.25],
                    "attenuationDistance": 1.5,
                },
            },
        }
    )
    thick_slab = builder.add_material(
        {
            "name": "Thick slab",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.88, 0.93, 0.98, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.08,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {
                    "thicknessFactor": 3.0,
                    "attenuationColor": [0.55, 0.75, 0.9],
                    "attenuationDistance": 3.0,
                },
            },
        }
    )
    water = builder.add_material(
        {
            "name": "Water 1.33",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.95, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.05,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.33},
                "KHR_materials_volume": {
                    "thicknessFactor": 0.6,
                    "attenuationColor": [0.6, 0.85, 1.0],
                    "attenuationDistance": 2.5,
                },
            },
        }
    )
    diamond = builder.add_material(
        {
            "name": "Diamond 2.42",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.98, 0.98, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.02,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 2.42},
                "KHR_materials_volume": {"thicknessFactor": 0.35},
            },
        }
    )
    textured = builder.add_material(
        {
            "name": "Textured transmission",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.95, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
            "normalTexture": material_texture_info(normal),
            "extensions": {
                "KHR_materials_transmission": {
                    "transmissionFactor": 0.9,
                    "transmissionTexture": material_texture_info(
                        transmission_map, {"offset": [0.1, 0.2], "scale": [1.5, 1.0]}
                    ),
                },
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {
                    "thicknessFactor": 1.0,
                    "thicknessTexture": material_texture_info(
                        thickness_map, {"offset": [-0.1, 0.05], "rotation": 0.2}
                    ),
                    "attenuationColor": [0.8, 0.9, 1.0],
                    "attenuationDistance": 4.0,
                },
            },
        }
    )
    opaque_control = builder.add_material(
        {
            "name": "Transmission-off control",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(7.5, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.8, segments=40, rings=20
    )
    sphere_tangents = uv_sphere_tangents(segments=40, rings=20)
    slab_positions, slab_normals, slab_uvs, slab_indices = box(0.75)

    roots = [builder.add_node("Ground node", mesh=ground_mesh)]
    glass_materials = (
        ("Clear glass", clear_glass),
        ("Frosted glass", frosted_glass),
        ("Tinted volume", tinted_volume),
        ("Thick slab", thick_slab),
        ("Water 1.33", water),
        ("Diamond 2.42", diamond),
        ("Textured transmission", textured),
        ("Transmission-off control", opaque_control),
    )
    for index, (name, material) in enumerate(glass_materials):
        if material == thick_slab:
            mesh = builder.add_mesh(
                name, slab_positions, slab_normals, slab_uvs, slab_indices, material
            )
            roots.append(
                builder.add_node(
                    f"{name} node", mesh=mesh, translation=(-5.25 + index * 1.5, 0.75, 0.0)
                )
            )
            continue
        mesh = builder.add_mesh(
            name,
            sphere_positions,
            sphere_normals,
            sphere_uvs,
            sphere_indices,
            material,
            tangents=sphere_tangents,
        )
        roots.append(
            builder.add_node(
                f"{name} node", mesh=mesh, translation=(-5.25 + index * 1.5, 1.0, 0.0)
            )
        )

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.97, 0.92], "intensity": 2.2}],
        [(0, sun_node, None, (0.4, -1.0, 0.3))],
    )

    document = builder.document(roots, "mr material transmission showcase")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_transmission",
        "KHR_materials_volume",
        "KHR_materials_ior",
        "KHR_lights_punctual",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_transmission",
        "KHR_materials_volume",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(
        document,
        bytes(builder.binary),
        MODEL_DIR / "material_transmission_showcase.glb",
    )


def build_material_diffuse_transmission_showcase() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    diffuse_mask = builder.add_texture(
        builder.add_image(make_diffuse_transmission_mask(), "diffuse transmission mask"),
        repeat,
    )
    diffuse_color = builder.add_texture(
        builder.add_image(make_diffuse_transmission_color(), "diffuse transmission colour"),
        repeat,
    )

    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.32, 0.35, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    opaque_control = builder.add_material(
        {
            "name": "Opaque control",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.55, 0.55, 0.55, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
        }
    )
    frosted_panel = builder.add_material(
        {
            "name": "Frosted panel",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.93, 0.95, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.35,
            },
            "extensions": {
                "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.9},
            },
        }
    )
    tinted_panel = builder.add_material(
        {
            "name": "Tinted panel",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.95, 0.9, 0.8, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.25,
            },
            "extensions": {
                "KHR_materials_diffuse_transmission": {
                    "diffuseTransmissionFactor": 0.85,
                    "diffuseTransmissionColorFactor": [1.0, 0.55, 0.35],
                },
            },
        }
    )
    textured_diffuse = builder.add_material(
        {
            "name": "Textured diffuse",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.85, 0.9, 0.95, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {
                "KHR_materials_diffuse_transmission": {
                    "diffuseTransmissionFactor": 0.9,
                    "diffuseTransmissionTexture": material_texture_info(
                        diffuse_mask, {"offset": [0.1, 0.2], "scale": [1.5, 1.0]}
                    ),
                    "diffuseTransmissionColorFactor": [0.7, 0.9, 1.0],
                    "diffuseTransmissionColorTexture": material_texture_info(
                        diffuse_color, {"offset": [-0.1, 0.05], "rotation": 0.2}
                    ),
                },
            },
        }
    )
    rough_diffuse = builder.add_material(
        {
            "name": "Rough diffuse",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.92, 0.92, 0.9, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.75,
            },
            "extensions": {
                "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.8},
            },
        }
    )
    dispersion_glass = builder.add_material(
        {
            "name": "Dispersion glass",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.95, 0.97, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.05,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.6},
                "KHR_materials_volume": {
                    "thicknessFactor": 0.8,
                    "attenuationColor": [0.95, 0.97, 1.0],
                    "attenuationDistance": 6.0,
                },
                "KHR_materials_dispersion": {"dispersion": 0.9},
            },
        }
    )
    dispersion_off = builder.add_material(
        {
            "name": "Dispersion off",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.95, 0.97, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.05,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.6},
                "KHR_materials_volume": {
                    "thicknessFactor": 0.8,
                    "attenuationColor": [0.95, 0.97, 1.0],
                    "attenuationDistance": 6.0,
                },
                "KHR_materials_dispersion": {"dispersion": 0.0},
            },
        }
    )
    overridden_diffuse = builder.add_material(
        {
            "name": "Transmission override",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.94, 0.96, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.1,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {"thicknessFactor": 0.5},
                "KHR_materials_diffuse_transmission": {
                    "diffuseTransmissionFactor": 0.8,
                    "diffuseTransmissionColorFactor": [1.0, 0.3, 0.3],
                },
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(7.5, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.8, segments=40, rings=20
    )
    sphere_tangents = uv_sphere_tangents(segments=40, rings=20)

    roots = [builder.add_node("Ground node", mesh=ground_mesh)]
    showcase_materials = (
        ("Opaque control", opaque_control),
        ("Frosted panel", frosted_panel),
        ("Tinted panel", tinted_panel),
        ("Textured diffuse", textured_diffuse),
        ("Rough diffuse", rough_diffuse),
        ("Dispersion glass", dispersion_glass),
        ("Dispersion off", dispersion_off),
        ("Transmission override", overridden_diffuse),
    )
    for index, (name, material) in enumerate(showcase_materials):
        mesh = builder.add_mesh(
            name,
            sphere_positions,
            sphere_normals,
            sphere_uvs,
            sphere_indices,
            material,
            tangents=sphere_tangents,
        )
        roots.append(
            builder.add_node(
                f"{name} node", mesh=mesh, translation=(-5.25 + index * 1.5, 1.0, 0.0)
            )
        )

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    add_punctual_lights(
        builder,
        [{"name": "Key sun", "type": "directional", "color": [1.0, 0.97, 0.92], "intensity": 2.2}],
        [(0, sun_node, None, (0.4, -1.0, 0.3))],
    )

    document = builder.document(roots, "mr material diffuse transmission showcase")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_diffuse_transmission",
        "KHR_materials_transmission",
        "KHR_materials_volume",
        "KHR_materials_ior",
        "KHR_materials_dispersion",
        "KHR_lights_punctual",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_diffuse_transmission",
        "KHR_materials_dispersion",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(
        document,
        bytes(builder.binary),
        MODEL_DIR / "material_diffuse_transmission_showcase.glb",
    )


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


def build_material_shading_extension_fixtures() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)
    checker = builder.add_texture(builder.add_image(make_material_checker(), "checker"), repeat)
    alpha = builder.add_texture(builder.add_image(make_alpha(), "alpha"), clamp)

    specular_transform = {"offset": [0.3, -0.2], "rotation": 0.4, "scale": [1.5, 2.0]}
    specular_color_transform = {"offset": [-0.15, 0.45], "scale": [0.75, 1.25]}

    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.8},
        }
    )
    unlit = builder.add_material(
        {
            "name": "Unlit",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.5, 0.2, 1.0],
                "baseColorTexture": material_texture_info(checker, {"offset": [0.1, 0.2]}),
                "metallicFactor": 1.0,
                "roughnessFactor": 0.1,
            },
            "emissiveFactor": [1.0, 0.0, 0.0],
            "extensions": {"KHR_materials_unlit": {}},
        }
    )
    water = builder.add_material(
        {
            "name": "Water",
            "pbrMetallicRoughness": {"baseColorFactor": [0.4, 0.7, 0.9, 1.0]},
            "extensions": {"KHR_materials_ior": {"ior": 1.33}},
        }
    )
    glass = builder.add_material(
        {
            "name": "Glass",
            "pbrMetallicRoughness": {"baseColorFactor": [0.9, 0.95, 0.9, 1.0]},
            "extensions": {"KHR_materials_ior": {}},
        }
    )
    legacy = builder.add_material(
        {
            "name": "Legacy",
            "pbrMetallicRoughness": {"baseColorFactor": [0.6, 0.6, 0.6, 1.0]},
            "extensions": {"KHR_materials_ior": {"ior": 0.0}},
        }
    )
    tinted = builder.add_material(
        {
            "name": "Tinted specular",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.2, 0.25, 0.3, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.35,
            },
            "extensions": {
                "KHR_materials_specular": {
                    "specularFactor": 0.25,
                    "specularColorFactor": [0.5, 1.5, 2.0],
                    "specularTexture": material_texture_info(alpha, specular_transform),
                    "specularColorTexture": material_texture_info(
                        checker, specular_color_transform
                    ),
                }
            },
        }
    )
    combined = builder.add_material(
        {
            "name": "Combined",
            "pbrMetallicRoughness": {"metallicFactor": 0.2, "roughnessFactor": 0.5},
            "extensions": {
                "KHR_materials_ior": {"ior": 1.8},
                "KHR_materials_specular": {"specularFactor": 0.75},
            },
        }
    )

    shading_materials = (plain, unlit, water, glass, legacy, tinted, combined)
    positions, normals, uvs, indices = box(0.5)
    roots = []
    for index, material in enumerate(shading_materials):
        mesh = builder.add_mesh(f"Box {index}", positions, normals, uvs, indices, material)
        roots.append(
            builder.add_node(f"Box {index}", mesh=mesh, translation=(index * 1.5, 0.0, 0.0))
        )

    document = builder.document(roots, "mr material shading extension fixtures")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_unlit",
        "KHR_materials_ior",
        "KHR_materials_specular",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_unlit",
        "KHR_materials_ior",
        "KHR_materials_specular",
    ]
    write_glb(
        document,
        bytes(builder.binary),
        FIXTURE_DIR / "material_shading_extensions.glb",
    )

    def write_shading_failure(name: str, extensions_used: list[str], material_extension: dict) -> None:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        builder.add_texture(builder.add_image(make_material_checker(), "checker"), repeat)
        material = builder.add_material(
            {
                "name": "Broken",
                "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1.0]},
                "extensions": material_extension,
            }
        )
        positions, normals, uvs, indices = box(0.5)
        mesh = builder.add_mesh("Box", positions, normals, uvs, indices, material)
        root = builder.add_node("Box", mesh=mesh)
        document = builder.document([root], "mr material shading extension fixtures")
        document["extensionsUsed"] = extensions_used
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    write_shading_failure(
        "material_bad_ior_value.glb",
        ["KHR_materials_ior"],
        {"KHR_materials_ior": {"ior": 0.5}},
    )
    write_shading_failure(
        "material_bad_ior_type.glb",
        ["KHR_materials_ior"],
        {"KHR_materials_ior": {"ior": "glass"}},
    )
    write_shading_failure(
        "material_bad_specular_factor.glb",
        ["KHR_materials_specular"],
        {"KHR_materials_specular": {"specularFactor": 1.5}},
    )
    write_shading_failure(
        "material_bad_specular_color.glb",
        ["KHR_materials_specular"],
        {"KHR_materials_specular": {"specularColorFactor": [1.0, 1.0]}},
    )
    write_shading_failure(
        "material_bad_specular_texture.glb",
        ["KHR_materials_specular"],
        {"KHR_materials_specular": {"specularTexture": {"index": 99}}},
    )
    write_shading_failure(
        "material_bad_specular_transform.glb",
        ["KHR_texture_transform", "KHR_materials_specular"],
        {
            "KHR_materials_specular": {
                "specularTexture": material_texture_info(0, {"offset": [0.5]})
            }
        },
    )


def build_material_layers_extension_fixtures() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    clamp = builder.add_sampler(repeat=False)
    checker = builder.add_texture(
        builder.add_image(make_material_checker(), "checker"), repeat
    )
    alpha = builder.add_texture(builder.add_image(make_alpha(), "alpha"), clamp)
    normal = builder.add_texture(builder.add_image(make_normal(), "normal"), repeat)
    albedo = builder.add_texture(builder.add_image(make_albedo(), "albedo"), repeat)
    flow = builder.add_texture(
        builder.add_image(make_anisotropy_flow(), "anisotropy flow"), repeat
    )
    film = builder.add_texture(
        builder.add_image(make_film_thickness(), "film thickness"), repeat
    )

    transforms = {
        "clearcoat": {"offset": [0.1, 0.2], "rotation": 0.3, "scale": [1.5, 2.0]},
        "clearcoatRoughness": {"offset": [-0.2, 0.4], "scale": [0.5, 1.5]},
        "clearcoatNormal": {"rotation": -0.15, "scale": [1.0, 1.5]},
        "sheenColor": {"offset": [0.3, -0.2], "scale": [2.0, 1.5]},
        "sheenRoughness": {"offset": [0.05, 0.05], "rotation": 0.1, "scale": [1.25, 1.25]},
        "anisotropy": {"offset": [0.4, 0.1], "rotation": 0.2, "scale": [1.5, 1.0]},
        "iridescence": {"offset": [0.15, 0.35], "scale": [0.75, 2.0]},
        "thickness": {"offset": [-0.1, 0.25], "rotation": 0.35, "scale": [2.0, 1.25]},
    }

    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.6},
        }
    )
    coat_normal = material_texture_info(normal, transforms["clearcoatNormal"])
    coat_normal["scale"] = 0.5
    clearcoat = builder.add_material(
        {
            "name": "Clearcoat",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.6, 0.6, 0.6, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.5,
            },
            "extensions": {
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 0.8,
                    "clearcoatRoughnessFactor": 0.25,
                    "clearcoatTexture": material_texture_info(
                        checker, transforms["clearcoat"]
                    ),
                    "clearcoatRoughnessTexture": material_texture_info(
                        alpha, transforms["clearcoatRoughness"]
                    ),
                    "clearcoatNormalTexture": coat_normal,
                }
            },
        }
    )
    sheen = builder.add_material(
        {
            "name": "Sheen",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.2, 0.25, 0.3, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.6,
            },
            "extensions": {
                "KHR_materials_sheen": {
                    "sheenColorFactor": [0.9, 0.4, 0.2],
                    "sheenRoughnessFactor": 0.35,
                    "sheenColorTexture": material_texture_info(
                        albedo, transforms["sheenColor"]
                    ),
                    "sheenRoughnessTexture": material_texture_info(
                        checker, transforms["sheenRoughness"]
                    ),
                }
            },
        }
    )
    anisotropy = builder.add_material(
        {
            "name": "Anisotropy",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.5, 0.5, 0.5, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.35,
            },
            "extensions": {
                "KHR_materials_anisotropy": {
                    "anisotropyStrength": 0.7,
                    "anisotropyRotation": 0.9,
                    "anisotropyTexture": material_texture_info(
                        flow, transforms["anisotropy"]
                    ),
                }
            },
        }
    )
    iridescence = builder.add_material(
        {
            "name": "Iridescence",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.1, 0.1, 0.1, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {
                "KHR_materials_iridescence": {
                    "iridescenceFactor": 0.6,
                    "iridescenceIor": 1.4,
                    "iridescenceThicknessMinimum": 200.0,
                    "iridescenceThicknessMaximum": 500.0,
                    "iridescenceTexture": material_texture_info(
                        checker, transforms["iridescence"]
                    ),
                    "iridescenceThicknessTexture": material_texture_info(
                        film, transforms["thickness"]
                    ),
                }
            },
        }
    )
    coated_fabric = builder.add_material(
        {
            "name": "Coated fabric",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.35, 0.2, 0.2, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.7,
            },
            "extensions": {
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 0.5,
                    "clearcoatRoughnessFactor": 0.6,
                },
                "KHR_materials_sheen": {
                    "sheenColorFactor": [0.5, 0.6, 0.7],
                    "sheenRoughnessFactor": 0.5,
                },
            },
        }
    )
    full = builder.add_material(
        {
            "name": "Full",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.4, 0.4, 0.4, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.45,
            },
            "extensions": {
                "KHR_materials_clearcoat": {
                    "clearcoatFactor": 0.9,
                    "clearcoatRoughnessFactor": 0.1,
                    "clearcoatTexture": material_texture_info(
                        checker, transforms["clearcoat"]
                    ),
                    "clearcoatNormalTexture": material_texture_info(
                        normal, transforms["clearcoatNormal"]
                    ),
                },
                "KHR_materials_sheen": {
                    "sheenColorFactor": [0.3, 0.5, 0.4],
                    "sheenRoughnessFactor": 0.2,
                    "sheenColorTexture": material_texture_info(
                        albedo, transforms["sheenColor"]
                    ),
                },
                "KHR_materials_anisotropy": {
                    "anisotropyStrength": 0.4,
                    "anisotropyRotation": -0.5,
                    "anisotropyTexture": material_texture_info(
                        flow, transforms["anisotropy"]
                    ),
                },
                "KHR_materials_iridescence": {
                    "iridescenceFactor": 0.3,
                    "iridescenceIor": 2.0,
                    "iridescenceThicknessMinimum": 100.0,
                    "iridescenceThicknessMaximum": 300.0,
                    "iridescenceThicknessTexture": material_texture_info(
                        film, transforms["thickness"]
                    ),
                },
            },
        }
    )
    defaults = builder.add_material(
        {
            "name": "Defaults",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.5},
            "extensions": {
                "KHR_materials_clearcoat": {},
                "KHR_materials_sheen": {},
                "KHR_materials_anisotropy": {},
                "KHR_materials_iridescence": {},
            },
        }
    )

    layer_materials = (
        plain,
        clearcoat,
        sheen,
        anisotropy,
        iridescence,
        coated_fabric,
        full,
        defaults,
    )
    positions, normals, uvs, indices = box(0.5)
    roots = []
    for index, material in enumerate(layer_materials):
        mesh = builder.add_mesh(f"Box {index}", positions, normals, uvs, indices, material)
        roots.append(
            builder.add_node(f"Box {index}", mesh=mesh, translation=(index * 1.5, 0.0, 0.0))
        )

    document = builder.document(roots, "mr material layers extension fixtures")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_clearcoat",
        "KHR_materials_sheen",
        "KHR_materials_anisotropy",
        "KHR_materials_iridescence",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_clearcoat",
        "KHR_materials_sheen",
        "KHR_materials_anisotropy",
        "KHR_materials_iridescence",
    ]
    write_glb(
        document,
        bytes(builder.binary),
        FIXTURE_DIR / "material_layers_extensions.glb",
    )

    def write_layer_failure(name: str, extensions_used: list[str], make_extension) -> None:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        texture = builder.add_texture(
            builder.add_image(make_material_checker(), "checker"), repeat
        )
        material = builder.add_material(
            {
                "name": "Broken",
                "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1.0]},
                "extensions": make_extension(texture),
            }
        )
        positions, normals, uvs, indices = box(0.5)
        mesh = builder.add_mesh("Box", positions, normals, uvs, indices, material)
        root = builder.add_node("Box", mesh=mesh)
        document = builder.document([root], "mr material layers extension fixtures")
        document["extensionsUsed"] = extensions_used
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    write_layer_failure(
        "material_bad_clearcoat_factor.glb",
        ["KHR_materials_clearcoat"],
        lambda texture: {"KHR_materials_clearcoat": {"clearcoatFactor": 1.5}},
    )
    write_layer_failure(
        "material_bad_clearcoat_roughness.glb",
        ["KHR_materials_clearcoat"],
        lambda texture: {"KHR_materials_clearcoat": {"clearcoatRoughnessFactor": -0.25}},
    )
    write_layer_failure(
        "material_bad_clearcoat_normal_scale.glb",
        ["KHR_materials_clearcoat"],
        lambda texture: {
            "KHR_materials_clearcoat": {
                "clearcoatNormalTexture": {"index": texture, "scale": "thick"}
            }
        },
    )
    write_layer_failure(
        "material_bad_clearcoat_normal_transform.glb",
        ["KHR_texture_transform", "KHR_materials_clearcoat"],
        lambda texture: {
            "KHR_materials_clearcoat": {
                "clearcoatNormalTexture": material_texture_info(
                    texture, {"offset": [0.25]}
                )
            }
        },
    )
    write_layer_failure(
        "material_bad_sheen_color.glb",
        ["KHR_materials_sheen"],
        lambda texture: {"KHR_materials_sheen": {"sheenColorFactor": [1.0, 0.5]}},
    )
    write_layer_failure(
        "material_bad_sheen_roughness.glb",
        ["KHR_materials_sheen"],
        lambda texture: {"KHR_materials_sheen": {"sheenRoughnessFactor": 1.5}},
    )
    write_layer_failure(
        "material_bad_anisotropy_strength.glb",
        ["KHR_materials_anisotropy"],
        lambda texture: {"KHR_materials_anisotropy": {"anisotropyStrength": 1.2}},
    )
    write_layer_failure(
        "material_bad_anisotropy_rotation.glb",
        ["KHR_materials_anisotropy"],
        lambda texture: {"KHR_materials_anisotropy": {"anisotropyRotation": "fast"}},
    )
    write_layer_failure(
        "material_bad_iridescence_ior.glb",
        ["KHR_materials_iridescence"],
        lambda texture: {"KHR_materials_iridescence": {"iridescenceIor": 0.8}},
    )
    write_layer_failure(
        "material_bad_iridescence_thickness.glb",
        ["KHR_materials_iridescence"],
        lambda texture: {
            "KHR_materials_iridescence": {"iridescenceThicknessMinimum": -25.0}
        },
    )


def build_material_transmission_extension_fixtures() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    transmission_map = builder.add_texture(
        builder.add_image(make_transmission_map(), "transmission map"), repeat
    )
    thickness_map = builder.add_texture(
        builder.add_image(make_thickness_map(), "thickness map"), repeat
    )

    transmission_transform = {
        "offset": [0.15, 0.25],
        "rotation": 0.35,
        "scale": [1.5, 2.0],
    }
    thickness_transform = {
        "offset": [-0.2, 0.1],
        "rotation": -0.4,
        "scale": [0.75, 1.25],
    }

    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.6},
        }
    )
    transmission = builder.add_material(
        {
            "name": "Transmission",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.94, 0.96, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.1,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 0.7},
            },
        }
    )
    textured = builder.add_material(
        {
            "name": "Textured transmission",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.85, 0.9, 0.95, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.25,
            },
            "extensions": {
                "KHR_materials_transmission": {
                    "transmissionFactor": 0.9,
                    "transmissionTexture": material_texture_info(
                        transmission_map, transmission_transform
                    ),
                },
                "KHR_materials_volume": {
                    "thicknessFactor": 0.8,
                    "thicknessTexture": material_texture_info(
                        thickness_map, thickness_transform
                    ),
                },
            },
        }
    )
    volume = builder.add_material(
        {
            "name": "Volume",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.4},
            "extensions": {
                "KHR_materials_volume": {
                    "thicknessFactor": 0.75,
                    "attenuationDistance": 2.5,
                    "attenuationColor": [0.8, 0.9, 0.95],
                },
            },
        }
    )
    tinted_volume = builder.add_material(
        {
            "name": "Tinted volume",
            "pbrMetallicRoughness": {
                "baseColorFactor": [1.0, 0.9, 0.85, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.15,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 0.5},
                "KHR_materials_volume": {
                    "thicknessFactor": 1.25,
                    "attenuationDistance": 0.75,
                    "attenuationColor": [0.9, 0.3, 0.2],
                },
            },
        }
    )
    water_ior = builder.add_material(
        {
            "name": "IOR 1.33",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.95, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.05,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.33},
            },
        }
    )
    defaults = builder.add_material(
        {
            "name": "Defaults",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.5},
            "extensions": {"KHR_materials_transmission": {}},
        }
    )
    unlit_transmission = builder.add_material(
        {
            "name": "Unlit transmission",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.5, 0.2, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {
                "KHR_materials_unlit": {},
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
            },
        }
    )

    fixture_materials = (
        plain,
        transmission,
        textured,
        volume,
        tinted_volume,
        water_ior,
        defaults,
        unlit_transmission,
    )
    positions, normals, uvs, indices = box(0.5)
    roots = []
    for index, material in enumerate(fixture_materials):
        mesh = builder.add_mesh(f"Box {index}", positions, normals, uvs, indices, material)
        roots.append(
            builder.add_node(f"Box {index}", mesh=mesh, translation=(index * 1.5, 0.0, 0.0))
        )

    document = builder.document(roots, "mr material transmission extension fixtures")
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_transmission",
        "KHR_materials_volume",
        "KHR_materials_ior",
        "KHR_materials_unlit",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_transmission",
        "KHR_materials_volume",
        "KHR_materials_ior",
        "KHR_materials_unlit",
    ]
    write_glb(
        document,
        bytes(builder.binary),
        FIXTURE_DIR / "material_transmission_extensions.glb",
    )

    def write_transmission_failure(name: str, make_extension) -> None:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        texture = builder.add_texture(
            builder.add_image(make_material_checker(), "checker"), repeat
        )
        material = builder.add_material(
            {
                "name": "Broken",
                "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1.0]},
                "extensions": make_extension(texture),
            }
        )
        positions, normals, uvs, indices = box(0.5)
        mesh = builder.add_mesh("Box", positions, normals, uvs, indices, material)
        root = builder.add_node("Box", mesh=mesh)
        document = builder.document([root], "mr material transmission extension fixtures")
        document["extensionsUsed"] = [
            "KHR_texture_transform",
            "KHR_materials_transmission",
            "KHR_materials_volume",
        ]
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    write_transmission_failure(
        "material_bad_transmission_factor.glb",
        lambda texture: {"KHR_materials_transmission": {"transmissionFactor": 1.5}},
    )
    write_transmission_failure(
        "material_bad_transmission_factor_type.glb",
        lambda texture: {"KHR_materials_transmission": {"transmissionFactor": "clear"}},
    )
    write_transmission_failure(
        "material_bad_transmission_texture.glb",
        lambda texture: {
            "KHR_materials_transmission": {"transmissionTexture": {"index": 99}}
        },
    )
    write_transmission_failure(
        "material_bad_transmission_transform.glb",
        lambda texture: {
            "KHR_materials_transmission": {
                "transmissionTexture": material_texture_info(
                    texture, {"offset": [0.25]}
                )
            }
        },
    )
    write_transmission_failure(
        "material_bad_thickness_factor.glb",
        lambda texture: {"KHR_materials_volume": {"thicknessFactor": -0.5}},
    )
    write_transmission_failure(
        "material_bad_thickness_transform.glb",
        lambda texture: {
            "KHR_materials_volume": {
                "thicknessTexture": material_texture_info(
                    texture, {"scale": [1.0, "wide"]}
                )
            }
        },
    )
    write_transmission_failure(
        "material_bad_attenuation_distance.glb",
        lambda texture: {"KHR_materials_volume": {"attenuationDistance": 0.0}},
    )
    write_transmission_failure(
        "material_bad_attenuation_distance_type.glb",
        lambda texture: {"KHR_materials_volume": {"attenuationDistance": "far"}},
    )
    write_transmission_failure(
        "material_bad_attenuation_color_shape.glb",
        lambda texture: {"KHR_materials_volume": {"attenuationColor": [1.0, 0.5]}},
    )
    write_transmission_failure(
        "material_bad_attenuation_color_range.glb",
        lambda texture: {"KHR_materials_volume": {"attenuationColor": [1.0, 0.5, 1.5]}},
    )


def build_material_diffuse_transmission_extension_fixtures() -> None:
    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    diffuse_mask = builder.add_texture(
        builder.add_image(make_diffuse_transmission_mask(), "diffuse transmission mask"),
        repeat,
    )
    diffuse_color = builder.add_texture(
        builder.add_image(make_diffuse_transmission_color(), "diffuse transmission colour"),
        repeat,
    )

    mask_transform = {
        "offset": [0.15, 0.25],
        "rotation": 0.35,
        "scale": [1.5, 2.0],
    }
    color_transform = {
        "offset": [-0.2, 0.1],
        "rotation": -0.4,
        "scale": [0.75, 1.25],
    }

    plain = builder.add_material(
        {
            "name": "Plain",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.6},
        }
    )
    diffuse = builder.add_material(
        {
            "name": "Diffuse",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.92, 0.95, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.4,
            },
            "extensions": {
                "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.6},
            },
        }
    )
    textured_diffuse = builder.add_material(
        {
            "name": "Textured diffuse",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.85, 0.9, 0.95, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.3,
            },
            "extensions": {
                "KHR_materials_diffuse_transmission": {
                    "diffuseTransmissionFactor": 0.75,
                    "diffuseTransmissionTexture": material_texture_info(
                        diffuse_mask, mask_transform
                    ),
                    "diffuseTransmissionColorFactor": [0.8, 0.9, 1.0],
                    "diffuseTransmissionColorTexture": material_texture_info(
                        diffuse_color, color_transform
                    ),
                },
            },
        }
    )
    transmission_override = builder.add_material(
        {
            "name": "Transmission override",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.94, 0.96, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.2,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 0.7},
                "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.9},
            },
        }
    )
    zero_transmission = builder.add_material(
        {
            "name": "Diffuse with transmission 0",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.9, 0.9, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.35,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 0.0},
                "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 0.5},
            },
        }
    )
    dispersion = builder.add_material(
        {
            "name": "Dispersion",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.95, 0.97, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.1,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.6},
                "KHR_materials_volume": {"thicknessFactor": 0.7},
                "KHR_materials_dispersion": {"dispersion": 0.8},
            },
        }
    )
    dispersion_without_volume = builder.add_material(
        {
            "name": "Dispersion without volume",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.9, 0.95, 1.0, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.15,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_dispersion": {"dispersion": 0.5},
            },
        }
    )
    empty_extensions = builder.add_material(
        {
            "name": "Empty extensions defaults",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.5},
            "extensions": {
                "KHR_materials_diffuse_transmission": {},
                "KHR_materials_dispersion": {},
            },
        }
    )

    fixture_materials = (
        plain,
        diffuse,
        textured_diffuse,
        transmission_override,
        zero_transmission,
        dispersion,
        dispersion_without_volume,
        empty_extensions,
    )
    positions, normals, uvs, indices = box(0.5)
    roots = []
    for index, material in enumerate(fixture_materials):
        mesh = builder.add_mesh(f"Box {index}", positions, normals, uvs, indices, material)
        roots.append(
            builder.add_node(f"Box {index}", mesh=mesh, translation=(index * 1.5, 0.0, 0.0))
        )

    document = builder.document(
        roots, "mr material diffuse transmission extension fixtures"
    )
    document["extensionsUsed"] = [
        "KHR_texture_transform",
        "KHR_materials_diffuse_transmission",
        "KHR_materials_transmission",
        "KHR_materials_volume",
        "KHR_materials_ior",
        "KHR_materials_dispersion",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_diffuse_transmission",
        "KHR_materials_dispersion",
    ]
    write_glb(
        document,
        bytes(builder.binary),
        FIXTURE_DIR / "material_diffuse_transmission_extensions.glb",
    )

    def write_diffuse_failure(name: str, make_extension) -> None:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        texture = builder.add_texture(
            builder.add_image(make_material_checker(), "checker"), repeat
        )
        material = builder.add_material(
            {
                "name": "Broken",
                "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1.0]},
                "extensions": make_extension(texture),
            }
        )
        positions, normals, uvs, indices = box(0.5)
        mesh = builder.add_mesh("Box", positions, normals, uvs, indices, material)
        root = builder.add_node("Box", mesh=mesh)
        document = builder.document(
            [root], "mr material diffuse transmission extension fixtures"
        )
        document["extensionsUsed"] = [
            "KHR_texture_transform",
            "KHR_materials_diffuse_transmission",
            "KHR_materials_dispersion",
        ]
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    write_diffuse_failure(
        "material_bad_diffuse_transmission_factor.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": 1.5}
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_transmission_factor_type.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {"diffuseTransmissionFactor": "frosted"}
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_transmission_texture.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {
                "diffuseTransmissionTexture": {"index": 99}
            }
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_transmission_transform.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {
                "diffuseTransmissionTexture": material_texture_info(
                    texture, {"offset": [0.25]}
                )
            }
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_color_factor_shape.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {
                "diffuseTransmissionColorFactor": [1.0, 0.5]
            }
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_color_factor_range.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {
                "diffuseTransmissionColorFactor": [1.0, 0.5, 1.5]
            }
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_color_texture.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {
                "diffuseTransmissionColorTexture": {"index": 99}
            }
        },
    )
    write_diffuse_failure(
        "material_bad_diffuse_color_transform.glb",
        lambda texture: {
            "KHR_materials_diffuse_transmission": {
                "diffuseTransmissionColorTexture": material_texture_info(
                    texture, {"scale": [1.0, "wide"]}
                )
            }
        },
    )
    write_diffuse_failure(
        "material_bad_dispersion_negative.glb",
        lambda texture: {"KHR_materials_dispersion": {"dispersion": -0.5}},
    )
    write_diffuse_failure(
        "material_bad_dispersion_type.glb",
        lambda texture: {"KHR_materials_dispersion": {"dispersion": "rainbow"}},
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


def build_quantized_showcase() -> None:
    """M5-05: one scene twice. The quantized file stores KHR_mesh_quantization
    integers; the float twin stores exactly the floats those integers decode to,
    so the pair has to render byte-identically on both backends."""
    albedo_png = make_albedo()
    normal_png = make_normal()
    orm_png = make_orm()
    ground_png = make_ground_albedo()

    def decoded_rows(rows, component_type, normalized):
        return [
            [float32(decode_component(value, component_type, normalized)) for value in row]
            for row in rows
        ]

    def quantized_rows(rows, component_type, normalized=True):
        return [
            [quantize_component(value, component_type, normalized) for value in row]
            for row in rows
        ]

    def build(quantized: bool) -> tuple[dict, bytes]:
        builder = GltfBuilder()
        repeat = builder.add_sampler(repeat=True)
        albedo = builder.add_texture(builder.add_image(albedo_png, "albedo"), repeat)
        normal = builder.add_texture(builder.add_image(normal_png, "normal"), repeat)
        orm = builder.add_texture(builder.add_image(orm_png, "orm"), repeat)
        ground_texture = builder.add_texture(
            builder.add_image(ground_png, "ground"), repeat
        )

        ground_material = builder.add_material(
            {
                "name": "Ground",
                "pbrMetallicRoughness": {
                    "baseColorTexture": material_texture_info(ground_texture),
                    "metallicFactor": 0.0,
                    "roughnessFactor": 0.9,
                },
            }
        )
        sphere_material = builder.add_material(
            {
                "name": "Quantized sphere",
                "pbrMetallicRoughness": {
                    "baseColorTexture": material_texture_info(albedo),
                    "metallicFactor": 0.05,
                    "roughnessFactor": 0.55,
                    "metallicRoughnessTexture": material_texture_info(orm),
                },
                "normalTexture": material_texture_info(normal),
            }
        )
        column_material = builder.add_material(
            {
                "name": "Quantized column",
                "pbrMetallicRoughness": {
                    "baseColorFactor": [0.16, 0.5, 0.52, 1.0],
                    "metallicFactor": 0.05,
                    "roughnessFactor": 0.42,
                },
            }
        )
        blob_material = builder.add_material(
            {
                "name": "Quantized blob",
                "pbrMetallicRoughness": {
                    "baseColorFactor": [0.75, 0.42, 0.2, 1.0],
                    "metallicFactor": 0.05,
                    "roughnessFactor": 0.35,
                },
                "emissiveFactor": [0.08, 0.03, 0.0],
            }
        )

        def emit(attribute, rows, type_name, component_type, normalized, *, bounds=False):
            if quantized or attribute == "JOINTS_0":
                # JOINTS_0 stays integer in both files; everything else becomes
                # the float the quantized file decodes to.
                return typed_accessor(
                    builder,
                    rows,
                    type_name,
                    component_type,
                    normalized=normalized,
                    bounds=bounds,
                )
            return typed_accessor(
                builder,
                decoded_rows(rows, component_type, normalized),
                type_name,
                COMPONENT_FLOAT,
            )

        def add_primitive_mesh(
            name, attributes, indices, material, *, targets=None, weights=None
        ):
            primitive = {
                "attributes": {
                    attribute: emit(
                        attribute,
                        rows,
                        type_name,
                        component_type,
                        normalized,
                        bounds=attribute == "POSITION",
                    )
                    for attribute, (
                        rows,
                        type_name,
                        component_type,
                        normalized,
                    ) in attributes.items()
                },
                "indices": add_index_accessor(builder, indices),
                "material": material,
                "mode": 4,
            }
            if targets is not None:
                primitive["targets"] = [
                    {
                        attribute: emit(
                            attribute, rows, type_name, component_type, normalized
                        )
                        for attribute, (
                            rows,
                            type_name,
                            component_type,
                            normalized,
                        ) in target.items()
                    }
                    for target in targets
                ]
            mesh = {"name": name, "primitives": [primitive]}
            if weights is not None:
                mesh["weights"] = weights
            builder.meshes.append(mesh)
            return len(builder.meshes) - 1

        # Ground: the unit quad is scaled by the node, so quantization stores the
        # full SHORT range; UVs and vertex colours are quantized too.
        ground_mesh = add_primitive_mesh(
            "Ground",
            {
                "POSITION": (
                    [(-32767, 0, -32767), (-32767, 0, 32767), (32767, 0, 32767), (32767, 0, -32767)],
                    "VEC3",
                    COMPONENT_INT16,
                    True,
                ),
                "NORMAL": ([(0, 127, 0)] * 4, "VEC3", COMPONENT_INT8, True),
                "TEXCOORD_0": (
                    [(0, 0), (0, 65535), (65535, 65535), (65535, 0)],
                    "VEC2",
                    COMPONENT_UINT16,
                    True,
                ),
                "COLOR_0": ([(210, 214, 222, 255)] * 4, "VEC4", COMPONENT_UINT8, True),
            },
            [0, 1, 2, 0, 2, 3],
            ground_material,
        )

        # Sphere: radius one with a 0.5 node scale standing in for the
        # dequantization transform an exporter would bake.
        sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
            1.0, segments=32, rings=16
        )
        sphere_tangents = uv_sphere_tangents(segments=32, rings=16)
        sphere_mesh = add_primitive_mesh(
            "Sphere",
            {
                "POSITION": (
                    quantized_rows(sphere_positions, COMPONENT_INT16),
                    "VEC3",
                    COMPONENT_INT16,
                    True,
                ),
                "NORMAL": (
                    quantized_rows(sphere_normals, COMPONENT_INT8),
                    "VEC3",
                    COMPONENT_INT8,
                    True,
                ),
                "TANGENT": (
                    quantized_rows(sphere_tangents, COMPONENT_INT8),
                    "VEC4",
                    COMPONENT_INT8,
                    True,
                ),
                "TEXCOORD_0": (
                    quantized_rows(sphere_uvs, COMPONENT_UINT16),
                    "VEC2",
                    COMPONENT_UINT16,
                    True,
                ),
            },
            sphere_indices,
            sphere_material,
        )

        # Column: bind-space positions live in [0, 0.6]; the inverse bind
        # matrices carry the 2x dequantization scale, so skinning stays
        # asset-side exactly like a node transform.
        (
            column_positions,
            column_normals,
            column_uvs,
            column_indices,
            column_joints,
            column_weights,
        ) = skinned_column(
            0.0, 0.6, [0.0, 0.2, 0.4, 0.6], base_radius=0.16, segments=16, rings_per_joint=4
        )
        column_mesh = add_primitive_mesh(
            "Column",
            {
                "POSITION": (
                    quantized_rows(column_positions, COMPONENT_INT16),
                    "VEC3",
                    COMPONENT_INT16,
                    True,
                ),
                "NORMAL": (
                    quantized_rows(column_normals, COMPONENT_INT8),
                    "VEC3",
                    COMPONENT_INT8,
                    True,
                ),
                "TEXCOORD_0": (
                    quantized_rows(column_uvs, COMPONENT_UINT16),
                    "VEC2",
                    COMPONENT_UINT16,
                    True,
                ),
                "JOINTS_0": (column_joints, "VEC4", COMPONENT_UINT8, False),
                "WEIGHTS_0": (column_weights, "VEC4", COMPONENT_UINT8, True),
            },
            column_indices,
            column_material,
        )

        # Blob: quantized morph deltas on top of quantized base attributes.
        blob_positions, blob_normals, blob_uvs, blob_indices = uv_sphere(
            0.5, segments=24, rings=12
        )
        blob_delta_positions = [
            (0.35 * normal[0], 0.35 * normal[1], 0.35 * normal[2])
            for normal in blob_normals
        ]
        blob_delta_normals = [
            (0.3 * normal[2], 0.2, -0.3 * normal[0]) for normal in blob_normals
        ]
        blob_mesh = add_primitive_mesh(
            "Morphing blob",
            {
                "POSITION": (
                    quantized_rows(blob_positions, COMPONENT_INT16),
                    "VEC3",
                    COMPONENT_INT16,
                    True,
                ),
                "NORMAL": (
                    quantized_rows(blob_normals, COMPONENT_INT8),
                    "VEC3",
                    COMPONENT_INT8,
                    True,
                ),
                "TEXCOORD_0": (
                    quantized_rows(blob_uvs, COMPONENT_UINT16),
                    "VEC2",
                    COMPONENT_UINT16,
                    True,
                ),
            },
            blob_indices,
            blob_material,
            targets=[
                {
                    "POSITION": (
                        quantized_rows(blob_delta_positions, COMPONENT_INT16),
                        "VEC3",
                        COMPONENT_INT16,
                        True,
                    ),
                    "NORMAL": (
                        quantized_rows(blob_delta_normals, COMPONENT_INT8),
                        "VEC3",
                        COMPONENT_INT8,
                        True,
                    ),
                }
            ],
            weights=[0.6],
        )

        roots: list[int] = [
            builder.add_node("Ground node", mesh=ground_mesh, scale=(6.0, 1.0, 6.0)),
            builder.add_node(
                "Quantized sphere node",
                mesh=sphere_mesh,
                translation=(-1.4, 0.5, 0.0),
                scale=(0.5, 0.5, 0.5),
            ),
        ]

        joint_heights = [0.0, 0.4, 0.8, 1.2]
        root_joint = builder.add_node("Column root joint")
        chain = [root_joint]
        for joint_index in range(1, len(joint_heights)):
            builder.nodes[chain[-1]]["children"] = [len(builder.nodes)]
            chain.append(
                builder.add_node(
                    f"Column joint {joint_index}",
                    translation=(
                        0.0,
                        joint_heights[joint_index] - joint_heights[joint_index - 1],
                        0.0,
                    ),
                )
            )
        inverse_binds = [
            [
                2.0, 0.0, 0.0, 0.0,
                0.0, 2.0, 0.0, 0.0,
                0.0, 0.0, 2.0, 0.0,
                0.0, -joint_height, 0.0, 1.0,
            ]
            for joint_height in joint_heights
        ]
        skin = builder.add_skin(chain, inverse_binds)
        roots.append(builder.add_node("Quantized column node", mesh=column_mesh, skin=skin))
        # Only the chain root is a scene root; the joints below it stay children.
        roots.append(root_joint)
        roots.append(
            builder.add_node(
                "Quantized blob node", mesh=blob_mesh, translation=(1.4, 0.75, 0.0)
            )
        )

        sun_node = builder.add_node("Sun node")
        roots.append(sun_node)
        add_punctual_lights(
            builder,
            [
                {
                    "name": "Key sun",
                    "type": "directional",
                    "color": [1.0, 0.97, 0.92],
                    "intensity": 2.4,
                }
            ],
            [(0, sun_node, None, (0.4, -1.0, 0.35))],
        )

        document = builder.document(roots, "mr quantized mesh showcase")
        document["extensionsUsed"] = ["KHR_lights_punctual"]
        if quantized:
            document["extensionsUsed"] = [
                "KHR_mesh_quantization",
                "KHR_lights_punctual",
            ]
            document["extensionsRequired"] = ["KHR_mesh_quantization"]
        document["extensions"] = builder.document_extensions
        return document, bytes(builder.binary)

    quantized_document, quantized_binary = build(True)
    write_glb(
        quantized_document, quantized_binary, MODEL_DIR / "quantized_showcase.glb"
    )
    float_document, float_binary = build(False)
    write_glb(float_document, float_binary, MODEL_DIR / "quantized_showcase_float.glb")


def build_material_variants_showcase() -> None:
    """M5-06: four core materials plus two variant-only ones. Variant 'Default'
    maps every mapped primitive back to its core material, so selecting it has
    to render byte-identically to no selection; 'Polished' and 'Showcase' swap
    the spheres and the cube, while the ground and the backboard stay put."""
    albedo_png = make_albedo()
    normal_png = make_normal()
    ground_png = make_ground_albedo()
    checker_png = make_material_checker()

    builder = GltfBuilder()
    repeat = builder.add_sampler(repeat=True)
    albedo = builder.add_texture(builder.add_image(albedo_png, "albedo"), repeat)
    normal = builder.add_texture(builder.add_image(normal_png, "normal"), repeat)
    ground_texture = builder.add_texture(builder.add_image(ground_png, "ground"), repeat)
    checker = builder.add_texture(builder.add_image(checker_png, "checker"), repeat)

    ground_material = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(ground_texture),
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    ceramic_material = builder.add_material(
        {
            "name": "Ceramic",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(albedo),
                "metallicFactor": 0.05,
                "roughnessFactor": 0.45,
            },
            "normalTexture": material_texture_info(normal),
        }
    )
    cube_material = builder.add_material(
        {
            "name": "Matte cube",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.72, 0.52, 0.32, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.6,
            },
        }
    )
    backboard_material = builder.add_material(
        {
            "name": "Backboard",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.22, 0.24, 0.3, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.85,
            },
        }
    )
    polished_material = builder.add_material(
        {
            "name": "Polished metal",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.95, 0.93, 0.88, 1.0],
                "metallicFactor": 1.0,
                "roughnessFactor": 0.08,
            },
        }
    )
    showcase_material = builder.add_material(
        {
            "name": "Showcase checker",
            "pbrMetallicRoughness": {
                "baseColorTexture": material_texture_info(checker),
                "metallicFactor": 0.0,
                "roughnessFactor": 0.55,
            },
            "emissiveTexture": material_texture_info(checker),
            "emissiveFactor": [0.6, 0.35, 0.15],
        }
    )

    def variant_mappings(core: int) -> dict:
        mappings = {"mappings": [
            {"material": core, "variants": [0]},
            {"material": polished_material, "variants": [1]},
            {"material": showcase_material, "variants": [2]},
        ]}
        return {"KHR_materials_variants": mappings}

    ground_positions, ground_normals, ground_uvs, ground_indices = ground_plane(5.0, 5.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, ground_uvs, ground_indices,
        ground_material,
    )

    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        1.0, segments=32, rings=16
    )
    sphere_mesh = builder.add_mesh(
        "Ceramic sphere",
        sphere_positions,
        sphere_normals,
        sphere_uvs,
        sphere_indices,
        ceramic_material,
        tangents=uv_sphere_tangents(segments=32, rings=16),
    )
    builder.meshes[sphere_mesh]["primitives"][0]["extensions"] = variant_mappings(
        ceramic_material
    )

    small_positions, small_normals, small_uvs, small_indices = uv_sphere(
        1.0, segments=24, rings=12
    )
    small_mesh = builder.add_mesh(
        "Second sphere",
        small_positions,
        small_normals,
        small_uvs,
        small_indices,
        ceramic_material,
        tangents=uv_sphere_tangents(segments=24, rings=12),
    )
    builder.meshes[small_mesh]["primitives"][0]["extensions"] = variant_mappings(
        ceramic_material
    )

    cube_positions, cube_normals, cube_uvs, cube_indices = box(0.5)
    cube_mesh = builder.add_mesh(
        "Cube", cube_positions, cube_normals, cube_uvs, cube_indices, cube_material
    )
    builder.meshes[cube_mesh]["primitives"][0]["extensions"] = variant_mappings(
        cube_material
    )

    backboard_mesh = builder.add_mesh(
        "Backboard", cube_positions, cube_normals, cube_uvs, cube_indices,
        backboard_material,
    )

    roots: list[int] = [
        builder.add_node("Ground node", mesh=ground_mesh),
        builder.add_node(
            "Ceramic sphere node",
            mesh=sphere_mesh,
            translation=(-1.6, 0.5, 0.0),
            scale=(0.5, 0.5, 0.5),
        ),
        builder.add_node(
            "Second sphere node",
            mesh=small_mesh,
            translation=(1.6, 0.5, 0.0),
            scale=(0.5, 0.5, 0.5),
        ),
        builder.add_node(
            "Cube node", mesh=cube_mesh, translation=(0.0, 0.5, -1.8)
        ),
        builder.add_node(
            "Backboard node",
            mesh=backboard_mesh,
            translation=(0.0, 1.5, -3.4),
            scale=(5.0, 3.0, 0.1),
        ),
    ]

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    add_punctual_lights(
        builder,
        [
            {
                "name": "Key sun",
                "type": "directional",
                "color": [1.0, 0.97, 0.92],
                "intensity": 2.4,
            }
        ],
        [(0, sun_node, None, (0.4, -1.0, 0.35))],
    )

    document = builder.document(roots, "mr material variants showcase")
    document["extensionsUsed"] = ["KHR_materials_variants", "KHR_lights_punctual"]
    document["extensions"] = {
        "KHR_materials_variants": {
            "variants": [{"name": "Default"}, {"name": "Polished"}, {"name": "Showcase"}]
        },
        **builder.document_extensions,
    }
    write_glb(
        document, bytes(builder.binary), MODEL_DIR / "material_variants_showcase.glb"
    )


def build_material_variant_fixtures() -> None:
    FIXTURE_DIR.mkdir(parents=True, exist_ok=True)
    variant_names = [{"name": "Red"}, {"name": "Green"}, {"name": "Blue"}]

    def add_box(builder, material, name):
        positions, normals, uvs, indices = box(0.5)
        mesh = builder.add_mesh(name, positions, normals, uvs, indices, material)
        return mesh, builder.add_node(name + " node", mesh=mesh)

    def add_mapping(builder, mesh, mappings):
        builder.meshes[mesh]["primitives"][0]["extensions"] = {
            "KHR_materials_variants": {"mappings": mappings}
        }

    def write(name, builder, roots, *, required=False, root=None):
        document = builder.document(roots, "mr material variant fixtures")
        document["extensionsUsed"] = ["KHR_materials_variants"]
        if required:
            document["extensionsRequired"] = ["KHR_materials_variants"]
        if root is not None:
            document["extensions"] = {"KHR_materials_variants": root}
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    def plain_material(name, **extra):
        material = {
            "name": name,
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.7, 0.7, 0.7, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.6,
            },
        }
        material.update(extra)
        return material

    # material_variants.glb: one primitive per coverage shape.
    builder = GltfBuilder()
    core = builder.add_material(plain_material("Core"))
    full_red = builder.add_material(plain_material("Full red"))
    full_green = builder.add_material(
        plain_material("Full green", alphaMode="MASK", alphaCutoff=0.25, doubleSided=True)
    )
    full_blue = builder.add_material(plain_material("Full blue"))
    partial_green = builder.add_material(plain_material("Partial green"))
    split_red = builder.add_material(plain_material("Split red"))
    split_blue = builder.add_material(plain_material("Split blue"))

    roots = []
    full_mesh, full_node = add_box(builder, core, "Full coverage")
    add_mapping(builder, full_mesh, [
        {"material": full_red, "variants": [0]},
        {"material": full_green, "variants": [1]},
        {"material": full_blue, "variants": [2]},
    ])
    roots.append(full_node)

    partial_mesh, partial_node = add_box(builder, core, "Partial coverage")
    add_mapping(builder, partial_mesh, [
        {"material": partial_green, "variants": [1]},
    ])
    roots.append(partial_node)

    unmapped_mesh, unmapped_node = add_box(builder, core, "No mapping")
    roots.append(unmapped_node)

    split_mesh, split_node = add_box(builder, core, "Two mappings")
    add_mapping(builder, split_mesh, [
        {"material": split_red, "variants": [0]},
        {"material": split_blue, "variants": [2]},
    ])
    roots.append(split_node)

    write("material_variants.glb", builder, roots, required=True, root={"variants": variant_names})

    # material_variants_duplicate.glb: name selection takes the first Twin.
    builder = GltfBuilder()
    core = builder.add_material(plain_material("Core"))
    first = builder.add_material(plain_material("First twin"))
    second = builder.add_material(plain_material("Second twin"))
    mesh, node = add_box(builder, core, "Twin box")
    add_mapping(builder, mesh, [
        {"material": first, "variants": [0]},
        {"material": second, "variants": [1]},
    ])
    write(
        "material_variants_duplicate.glb",
        builder,
        [node],
        root={"variants": [{"name": "Twin"}, {"name": "Twin"}]},
    )

    def negative(name, root, mappings=None):
        builder = GltfBuilder()
        material = builder.add_material(plain_material("Core"))
        mesh, node = add_box(builder, material, "Variant box")
        if mappings is not None:
            add_mapping(builder, mesh, mappings)
        write(name, builder, [node], root=root)

    negative("material_bad_variants_root.glb", {"variants": 5})
    negative("material_bad_variants_name.glb", {"variants": [{"name": "A"}, {"index": 1}]})
    negative(
        "material_bad_variants_mapping_material.glb",
        {"variants": [{"name": "A"}]},
        [{"material": 99, "variants": [0]}],
    )
    negative(
        "material_bad_variants_mapping_index.glb",
        {"variants": [{"name": "A"}]},
        [{"material": 0, "variants": [5]}],
    )
    negative(
        "material_bad_variants_empty_mappings.glb",
        {"variants": [{"name": "A"}]},
        [],
    )


def build_quantized_fixtures() -> None:
    FIXTURE_DIR.mkdir(parents=True, exist_ok=True)
    extension = ["KHR_mesh_quantization"]

    def write(name, builder, roots, *, used=None, required=None):
        document = builder.document(roots, "mr fixtures")
        if used is not None:
            document["extensionsUsed"] = used
        if required is not None:
            document["extensionsRequired"] = required
        write_glb(document, bytes(builder.binary), FIXTURE_DIR / name)

    def simple_builder():
        builder = GltfBuilder()
        material = builder.add_material(
            {
                "name": "Default",
                "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.8},
            }
        )
        return builder, material

    def add_triangle(builder, material, attributes, indices=None):
        primitive = {
            "attributes": attributes,
            "indices": add_index_accessor(builder, indices or [0, 1, 2]),
            "material": material,
            "mode": 4,
        }
        builder.meshes.append(
            {"name": "Quantized triangle", "primitives": [primitive]}
        )
        return len(builder.meshes) - 1

    triangle_positions = [(-16384, 0, 0), (16384, 0, 0), (0, 16384, 0)]

    def negative_triangle(name, attributes, *, declared=True):
        builder, material = simple_builder()
        accessors = {
            attribute: typed_accessor(
                builder,
                rows,
                type_name,
                component_type,
                normalized=normalized,
                bounds=attribute == "POSITION",
            )
            for attribute, (
                rows,
                type_name,
                component_type,
                normalized,
            ) in attributes.items()
        }
        mesh = add_triangle(builder, material, accessors)
        node = builder.add_node("Quantized triangle node", mesh=mesh)
        write(
            name,
            builder,
            [node],
            used=extension if declared else None,
            required=extension if declared else None,
        )

    # quantized_attributes.glb: every widened attribute kind at once, plus a
    # raw-integer mesh, a sparse accessor, quantized morph deltas and a skin.
    builder, material = simple_builder()
    attribute_mesh = add_triangle(
        builder,
        material,
        {
            "POSITION": typed_accessor(
                builder,
                [(-16384, 8192, 0), (16384, 8192, 0), (0, -16384, 8192)],
                "VEC3",
                COMPONENT_INT16,
                normalized=True,
                bounds=True,
            ),
            "NORMAL": typed_accessor(
                builder,
                [(0, 0, 127), (127, 0, 0), (0, -127, 0)],
                "VEC3",
                COMPONENT_INT8,
                normalized=True,
            ),
            "TANGENT": typed_accessor(
                builder,
                [(127, 0, 0, 127), (0, 127, 0, -127), (0, 0, 127, 127)],
                "VEC4",
                COMPONENT_INT8,
                normalized=True,
            ),
            "TEXCOORD_0": typed_accessor(
                builder,
                [(0, 0), (65535, 0), (32768, 65535)],
                "VEC2",
                COMPONENT_UINT16,
                normalized=True,
            ),
            "COLOR_0": typed_accessor(
                builder,
                [(255, 128, 0, 255), (0, 255, 128, 255), (128, 0, 255, 128)],
                "VEC4",
                COMPONENT_UINT8,
                normalized=True,
            ),
        },
    )
    attribute_node = builder.add_node(
        "Quantized attributes node", mesh=attribute_mesh, scale=(0.5, 0.5, 0.5)
    )

    raw_mesh = add_triangle(
        builder,
        material,
        {
            "POSITION": typed_accessor(
                builder,
                [(100, 0, -100), (300, 0, 0), (100, 200, 0)],
                "VEC3",
                COMPONENT_INT16,
                normalized=False,
                bounds=True,
            ),
            "TEXCOORD_0": typed_accessor(
                builder, [(0, 0), (2, 0), (1, 2)], "VEC2", COMPONENT_UINT16
            ),
        },
    )
    raw_node = builder.add_node(
        "Unnormalized node",
        mesh=raw_mesh,
        translation=(1.0, 0.0, 0.0),
        scale=(0.5, 0.5, 0.5),
    )

    # Sparse quantized accessor with no base bufferView: the base is zeros and
    # the min/max stay in quantized units for the importer to ignore.
    sparse_index_view = builder.add_view(struct.pack("<2H", 0, 2))
    sparse_value_view = builder.add_view(
        b"".join(struct.pack("<3H", *row) for row in [(0, 32767, 0), (32767, 32767, 0)])
    )
    builder.accessors.append(
        {
            "componentType": COMPONENT_UINT16,
            "count": 3,
            "type": "VEC3",
            "normalized": True,
            "min": [0, 0, 0],
            "max": [32767, 32767, 0],
            "sparse": {
                "count": 2,
                "indices": {
                    "bufferView": sparse_index_view,
                    "componentType": COMPONENT_UINT16,
                },
                "values": {"bufferView": sparse_value_view},
            },
        }
    )
    sparse_mesh = add_triangle(
        builder, material, {"POSITION": len(builder.accessors) - 1}
    )
    sparse_node = builder.add_node("Sparse quantized node", mesh=sparse_mesh)

    morph_mesh = add_triangle(
        builder,
        material,
        {
            "POSITION": typed_accessor(
                builder,
                [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)],
                "VEC3",
                COMPONENT_FLOAT,
                bounds=True,
            ),
            "NORMAL": typed_accessor(
                builder, [(0.0, 0.0, 1.0)] * 3, "VEC3", COMPONENT_FLOAT
            ),
        },
    )
    builder.meshes[morph_mesh]["primitives"][0]["targets"] = [
        {
            "POSITION": typed_accessor(
                builder,
                [(-16384, 0, 0), (0, 16384, 0), (0, 0, -16384)],
                "VEC3",
                COMPONENT_INT16,
                normalized=True,
            ),
            "NORMAL": typed_accessor(
                builder,
                [(0, 127, 0), (0, 0, 127), (-127, 0, 0)],
                "VEC3",
                COMPONENT_INT8,
                normalized=True,
            ),
        },
        {
            "POSITION": typed_accessor(
                builder,
                [(100, 0, 0), (0, -200, 0), (0, 0, 300)],
                "VEC3",
                COMPONENT_INT16,
                normalized=False,
            ),
        },
    ]
    builder.meshes[morph_mesh]["weights"] = [0.25, 0.5]
    morph_node = builder.add_node("Quantized morph node", mesh=morph_mesh)

    skin_mesh = add_triangle(
        builder,
        material,
        {
            "POSITION": typed_accessor(
                builder,
                [(-8192, 0, 0), (8192, 0, 0), (0, 16384, 0)],
                "VEC3",
                COMPONENT_INT16,
                normalized=True,
                bounds=True,
            ),
            "JOINTS_0": typed_accessor(
                builder,
                [(0, 1, 0, 0), (1, 0, 0, 0), (0, 0, 0, 0)],
                "VEC4",
                COMPONENT_UINT8,
            ),
            "WEIGHTS_0": typed_accessor(
                builder,
                [(128, 127, 0, 0), (255, 0, 0, 0), (0, 255, 0, 0)],
                "VEC4",
                COMPONENT_UINT8,
                normalized=True,
            ),
        },
    )
    joint0 = builder.add_node("Skin joint 0")
    joint1 = builder.add_node("Skin joint 1", translation=(0.0, 1.0, 0.0))
    skin = builder.add_skin(
        [joint0, joint1],
        [
            [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0],
            [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0, 1.0],
        ],
    )
    skin_node = builder.add_node("Quantized skin node", mesh=skin_mesh, skin=skin)
    write(
        "quantized_attributes.glb",
        builder,
        [attribute_node, raw_node, sparse_node, morph_node, joint0, joint1, skin_node],
        used=extension,
        required=extension,
    )

    for name, required in (
        ("quantized_required.glb", True),
        ("quantized_used_only.glb", False),
    ):
        builder, material = simple_builder()
        mesh = add_triangle(
            builder,
            material,
            {
                "POSITION": typed_accessor(
                    builder,
                    [(-32767, 0, 0), (32767, 0, 0), (0, 32767, 0)],
                    "VEC3",
                    COMPONENT_INT16,
                    normalized=True,
                    bounds=True,
                )
            },
        )
        node = builder.add_node("Quantized triangle node", mesh=mesh)
        write(
            name,
            builder,
            [node],
            used=extension,
            required=extension if required else None,
        )

    # Base-attribute rejections: each names the offending attribute.
    negative_triangle(
        "quantized_bad_position_type.glb",
        {"POSITION": (triangle_positions, "VEC3", COMPONENT_INT32, False)},
    )
    negative_triangle(
        "quantized_missing_declaration.glb",
        {"POSITION": (triangle_positions, "VEC3", COMPONENT_INT16, True)},
        declared=False,
    )
    negative_triangle(
        "quantized_bad_normal.glb",
        {
            "POSITION": (triangle_positions, "VEC3", COMPONENT_INT16, True),
            "NORMAL": (
                [(0, 0, 32767), (32767, 0, 0), (0, -32767, 0)],
                "VEC3",
                COMPONENT_INT16,
                False,
            ),
        },
    )
    negative_triangle(
        "quantized_bad_tangent.glb",
        {
            "POSITION": (triangle_positions, "VEC3", COMPONENT_INT16, True),
            "TANGENT": (
                [(32767, 0, 0, 32767), (0, 32767, 0, 0), (0, 0, 32767, 32767)],
                "VEC4",
                COMPONENT_UINT16,
                True,
            ),
        },
    )
    negative_triangle(
        "quantized_bad_texcoord.glb",
        {
            "POSITION": (triangle_positions, "VEC3", COMPONENT_INT16, True),
            "TEXCOORD_0": ([(0, 0), (1, 0), (0, 1)], "VEC2", COMPONENT_INT32, False),
        },
    )
    negative_triangle(
        "quantized_bad_color.glb",
        {
            "POSITION": (triangle_positions, "VEC3", COMPONENT_INT16, True),
            "COLOR_0": (
                [(127, 0, 0, 127), (0, 127, 0, 127), (0, 0, 127, 127)],
                "VEC4",
                COMPONENT_INT8,
                True,
            ),
        },
    )

    # Draco owns its buffers; a quantized accessor in the mapping is rejected
    # before any bitstream is read.
    builder, material = simple_builder()
    position = typed_accessor(
        builder, triangle_positions, "VEC3", COMPONENT_INT16, normalized=True, bounds=True
    )
    compressed_view = builder.add_view(bytes(16))
    builder.meshes.append(
        {
            "name": "Draco quantized triangle",
            "primitives": [
                {
                    "attributes": {"POSITION": position},
                    "indices": add_index_accessor(builder, [0, 1, 2]),
                    "material": material,
                    "mode": 4,
                    "extensions": {
                        "KHR_draco_mesh_compression": {
                            "bufferView": compressed_view,
                            "attributes": {"POSITION": 0},
                        }
                    },
                }
            ],
        }
    )
    node = builder.add_node("Draco quantized node", mesh=0)
    document = builder.document([node], "mr fixtures")
    document["extensionsUsed"] = ["KHR_mesh_quantization", "KHR_draco_mesh_compression"]
    document["extensionsRequired"] = [
        "KHR_mesh_quantization",
        "KHR_draco_mesh_compression",
    ]
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "quantized_draco.glb")

    # Morph deltas keep the lenient fallback: the asset loads and only the
    # offending target/attribute is dropped.
    builder, material = simple_builder()
    mesh = add_triangle(
        builder,
        material,
        {
            "POSITION": typed_accessor(
                builder,
                [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)],
                "VEC3",
                COMPONENT_FLOAT,
                bounds=True,
            ),
            "NORMAL": typed_accessor(
                builder, [(0.0, 0.0, 1.0)] * 3, "VEC3", COMPONENT_FLOAT
            ),
        },
    )
    builder.meshes[mesh]["primitives"][0]["targets"] = [
        {
            "POSITION": typed_accessor(
                builder,
                [(0, 16384, 0), (16384, 0, 0), (0, 0, 16384)],
                "VEC3",
                COMPONENT_UINT16,
                normalized=True,
            )
        }
    ]
    builder.meshes[mesh]["weights"] = [0.5]
    node = builder.add_node("Bad morph position node", mesh=mesh)
    write(
        "quantized_bad_morph_position.glb",
        builder,
        [node],
        used=extension,
        required=extension,
    )

    builder, material = simple_builder()
    mesh = add_triangle(
        builder,
        material,
        {
            "POSITION": typed_accessor(
                builder,
                [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)],
                "VEC3",
                COMPONENT_FLOAT,
                bounds=True,
            ),
            "NORMAL": typed_accessor(
                builder, [(0.0, 0.0, 1.0)] * 3, "VEC3", COMPONENT_FLOAT
            ),
        },
    )
    builder.meshes[mesh]["primitives"][0]["targets"] = [
        {
            "POSITION": typed_accessor(
                builder,
                [(-16384, 0, 0), (0, 16384, 0), (0, 0, -16384)],
                "VEC3",
                COMPONENT_INT16,
                normalized=True,
            ),
            "NORMAL": typed_accessor(
                builder,
                [(0, 32767, 0), (0, 0, 32767), (-32767, 0, 0)],
                "VEC3",
                COMPONENT_INT16,
                normalized=False,
            ),
        }
    ]
    builder.meshes[mesh]["weights"] = [0.5]
    node = builder.add_node("Bad morph normal node", mesh=mesh)
    write(
        "quantized_bad_morph_normal.glb",
        builder,
        [node],
        used=extension,
        required=extension,
    )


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
                    + struct.pack("<2x")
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

    # --- M1-08 asset identity -------------------------------------------------
    # outside.png is a real, decodable image one directory above the fixture
    # root: escape_root.gltf must be rejected because of the root guard, not
    # because the file is missing.
    (FIXTURE_DIR.parent / "outside.png").write_bytes(make_material_checker())

    identity_buffer = (
        b"".join(struct.pack("<3f", *p) for p in [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)])
        + struct.pack("<3H", 0, 1, 2)
        + struct.pack("<2x")
        + struct.pack("<6f", 0, 0, 1, 0, 0, 1)
    )

    def identity_document(images: list[dict], textures: list[dict], materials: list[dict]) -> dict:
        return {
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
            "materials": materials,
            "textures": textures,
            "images": images,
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
            "buffers": [{"byteLength": 68, "uri": data_uri(identity_buffer)}],
        }

    (FIXTURE_DIR / "escape_root.gltf").write_text(
        json.dumps(
            identity_document(
                [{"uri": "../outside.png"}],
                [{"source": 0}],
                [
                    {
                        "name": "Escaped",
                        "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
                    }
                ],
            ),
            indent=2,
        ),
        encoding="utf-8",
    )

    # case_key.gltf is loaded twice under two spellings of one path. The image
    # next to it must fold to one identity either way, and both opens must reach
    # the same bytes.
    (FIXTURE_DIR / "case_key_image.png").write_bytes(make_material_checker())
    (FIXTURE_DIR / "case_key.gltf").write_text(
        json.dumps(
            identity_document(
                [{"uri": "case_key_image.png"}],
                [{"source": 0}],
                [
                    {
                        "name": "Case",
                        "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
                    }
                ],
            ),
            indent=2,
        ),
        encoding="utf-8",
    )


def build_skinning_sampling() -> None:
    """Controlled skinning fixture: two-joint chain with known inverse bind
    matrices, UINT8 joints, normalized UINT8 weights, an extra ignored influence
    set, an all-zero-weight vertex, a skin without inverseBindMatrices and two
    nodes that must fall back to static rendering."""
    builder = GltfBuilder()
    material = builder.add_material(
        {
            "name": "Default",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.8},
        }
    )
    positions = [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)]
    normals = [(0.0, 0.0, 1.0)] * 3
    uvs = [(0.0, 0.0), (1.0, 0.0), (0.5, 1.0)]
    joints0 = [(0, 0, 0, 0), (0, 1, 77, 0), (0, 0, 0, 0)]
    weights0 = [(255, 0, 0, 0), (128, 100, 27, 0), (0, 0, 0, 0)]
    joints1 = [(0, 0, 0, 0)] * 3
    weights1 = [(0, 0, 0, 0)] * 3
    mesh = builder.add_mesh(
        "Skinned triangle",
        positions,
        normals,
        uvs,
        [0, 1, 2],
        material,
        joint_sets=[joints0, joints1],
        weight_sets=[weights0, weights1],
    )
    static_mesh = builder.add_mesh(
        "Static triangle", positions, normals, uvs, [0, 1, 2], material
    )

    root = builder.add_node("Root joint", children=[])
    joint = builder.add_node("Joint 1", translation=(0.0, 1.0, 0.0))
    builder.nodes[root]["children"] = [joint]
    ghost = builder.add_node("Ghost joint", translation=(0.0, 0.0, 9.0))

    identity = [
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    ]
    joint_inverse_bind = [
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, -1.0, 0.0, 1.0,
    ]
    skin0 = builder.add_skin([root, joint], [identity, joint_inverse_bind])
    skin1 = builder.add_skin([root])
    skin2 = builder.add_skin([ghost, root], [identity, identity])

    skinned_node = builder.add_node(
        "Skinned node", mesh=mesh, skin=skin0, translation=(5.0, 0.0, 0.0)
    )
    no_ibm_node = builder.add_node(
        "No IBM node", mesh=mesh, skin=skin1, translation=(-5.0, 0.0, 0.0)
    )
    ghost_skin_node = builder.add_node(
        "Ghost skin node", mesh=mesh, skin=skin2, translation=(0.0, 0.0, 5.0)
    )
    bad_skin_node = builder.add_node(
        "Bad skin node", mesh=mesh, skin=99, translation=(0.0, -5.0, 0.0)
    )
    missing_attributes_node = builder.add_node(
        "Missing attributes node", mesh=static_mesh, skin=skin0, translation=(0.0, 0.0, -5.0)
    )

    document = builder.document(
        [root, skinned_node, no_ibm_node, ghost_skin_node, bad_skin_node, missing_attributes_node],
        "mr test asset generator",
    )
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "skinning_sampling.glb")


def build_morph_sampling() -> None:
    """Controlled morph target fixture: the 16/32/48 byte delta layouts, weight
    defaults and clamping, the per-primitive target cap, invalid/absolute/unknown
    delta attributes, non-finite deltas, normal- and tangent-only targets, a
    multi-primitive mesh, morph combined with skinning, two nodes sharing one
    mesh, a duplicate mesh at a different vertex base and weights channels for
    every interpolation."""
    builder = GltfBuilder()
    material = builder.add_material(
        {
            "name": "Default",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.8},
        }
    )

    def delta_accessor(rows, **kwargs) -> int:
        return morph_delta_accessor(builder, rows, **kwargs)

    def add_morph_mesh(
        name: str,
        positions,
        *,
        normals=None,
        uvs=None,
        tangents=None,
        targets: list[dict] | None,
        weights: list[float] | None,
        extras: dict | None = None,
        joint_sets=None,
        weight_sets=None,
    ) -> int:
        mesh = builder.add_mesh(
            name,
            positions,
            normals,
            uvs,
            [0, 1, 2],
            material,
            tangents=tangents,
            joint_sets=joint_sets,
            weight_sets=weight_sets,
        )
        primitive = builder.meshes[mesh]["primitives"][0]
        if targets is not None:
            primitive["targets"] = targets
        if extras is not None:
            primitive["extras"] = extras
        if weights is not None:
            builder.meshes[mesh]["weights"] = weights
        return mesh

    triangle = [(-1.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 2.0, 0.0)]
    triangle_normals = [(0.0, 0.0, 1.0), (0.0, 1.0, 0.0), (1.0, 0.0, 0.0)]
    triangle_uvs = [(0.0, 0.0), (1.0, 0.0), (0.5, 1.0)]
    triangle_tangents = [(1.0, 0.0, 0.0, 1.0), (0.0, 1.0, 0.0, -1.0), (0.0, 0.0, 1.0, 1.0)]

    # 48 byte deltas: POSITION + NORMAL + TANGENT for two targets.
    full_targets = [
        {
            "POSITION": delta_accessor([(1.0, 0.0, 0.0), (0.0, 2.0, 0.0), (0.0, 0.0, 4.0)]),
            "NORMAL": delta_accessor([(0.0, 1.0, 0.0), (0.0, -2.0, 0.0), (0.0, 0.0, -1.0)]),
            "TANGENT": delta_accessor([(2.0, 0.0, 0.0), (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)]),
        },
        {
            "POSITION": delta_accessor([(0.0, 0.0, 1.0), (1.0, 1.0, 1.0), (-2.0, 0.0, 0.0)]),
            "NORMAL": delta_accessor([(0.0, 0.0, 0.0), (0.0, 0.0, 3.0), (0.0, 0.0, 0.0)]),
            "TANGENT": delta_accessor([(0.0, 0.0, 0.0), (0.0, 0.0, 0.0), (0.0, 4.0, 0.0)]),
        },
    ]
    full_mesh = add_morph_mesh(
        "Morph full",
        triangle,
        normals=triangle_normals,
        uvs=triangle_uvs,
        tangents=triangle_tangents,
        targets=full_targets,
        weights=[0.5, 0.0],
    )
    # Same content in a second mesh so the two blocks share nothing but values.
    duplicate_mesh = add_morph_mesh(
        "Morph full duplicate",
        triangle,
        normals=triangle_normals,
        uvs=triangle_uvs,
        tangents=triangle_tangents,
        targets=full_targets,
        weights=[0.5, 0.0],
    )

    position_mesh = add_morph_mesh(
        "Morph position only",
        [(0.0, -2.0, 0.0), (2.0, -2.0, 0.0), (1.0, 0.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {"POSITION": delta_accessor([(0.0, 0.0, 1.0), (0.0, 0.0, 2.0), (0.0, 0.0, 3.0)])}
        ],
        weights=[1.0],
    )

    normal_mesh = add_morph_mesh(
        "Morph position normal",
        [(0.0, 0.0, -3.0), (1.0, 0.0, -3.0), (0.0, 1.0, -3.0)],
        normals=[(0.0, 1.0, 0.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {
                "POSITION": delta_accessor([(0.0, 1.0, 0.0), (0.0, 2.0, 0.0), (0.0, 3.0, 0.0)]),
                "NORMAL": delta_accessor([(0.0, -2.0, 0.0), (0.0, 0.0, 0.0), (1.0, 0.0, 0.0)]),
            }
        ],
        weights=[0.0],
    )

    capped_mesh = add_morph_mesh(
        "Morph capped",
        [(4.0, 0.0, 0.0), (5.0, 0.0, 0.0), (4.0, 1.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {"POSITION": delta_accessor([(float(target), 0.0, 0.0)] * 3)}
            for target in range(17)
        ],
        weights=[2.0, -1.0, 0.5, 0.25] + [0.0] * 13,
    )

    bad_position_mesh = add_morph_mesh(
        "Morph bad position",
        [(0.0, 0.0, 4.0), (1.0, 0.0, 4.0), (0.0, 1.0, 4.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {
                # Two rows for a three-vertex primitive drops the whole target.
                "POSITION": delta_accessor([(0.0, 0.0, 0.0), (1.0, 0.0, 0.0)], count=2),
                "NORMAL": delta_accessor([(0.0, 1.0, 0.0)] * 3),
            },
            {
                "POSITION": delta_accessor([(0.0, 1.0, 0.0), (0.0, 0.0, 2.0), (1.0, 1.0, 1.0)]),
                "NORMAL": delta_accessor([(2.0, 0.0, 0.0)] * 3),
            },
        ],
        weights=None,
    )

    bad_normal_mesh = add_morph_mesh(
        "Morph bad normal",
        [(6.0, 0.0, 0.0), (7.0, 0.0, 0.0), (6.0, 1.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {
                "POSITION": delta_accessor([(1.0, 1.0, 1.0)] * 3),
                # Normalized integers are absolute-quantized values: attribute dropped.
                "NORMAL": delta_accessor(
                    [(0, 128, 0), (0, 255, 0), (1, 2, 3)],
                    component_type=COMPONENT_UINT8,
                    normalized=True,
                ),
            },
            {
                "POSITION": delta_accessor([(0.0, 0.0, 1.0)] * 3),
                "NORMAL": delta_accessor([(0.0, 0.0, 2.0)] * 3),
            },
        ],
        weights=[1.0, 0.0],
    )

    absolute_mesh = add_morph_mesh(
        "Morph absolute",
        [(2.0, 0.0, 4.0), (3.0, 0.0, 4.0), (2.0, 1.0, 4.0)],
        normals=[(0.0, 1.0, 0.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {
                "POSITION": delta_accessor([(0.0, 5.0, 0.0)] * 3),
                "NORMAL": delta_accessor([(0.0, 0.0, 2.0)] * 3),
            }
        ],
        weights=[1.0],
        extras={"targetAttributes": {"POSITION": ["Absolute"], "NORMAL": ["Relative"]}},
    )

    unknown_mesh = add_morph_mesh(
        "Morph unknown attribute",
        [(3.0, 4.0, 0.0), (4.0, 4.0, 0.0), (3.0, 5.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {
                "POSITION": delta_accessor([(0.0, 1.0, 0.0)] * 3),
                "TEXCOORD_0": delta_accessor([(0.0, 1.0), (1.0, 1.0), (0.5, 0.0)], type_name="VEC2"),
            }
        ],
        weights=[1.0],
    )

    nonfinite_mesh = add_morph_mesh(
        "Morph non-finite",
        [(5.0, 4.0, 0.0), (6.0, 4.0, 0.0), (5.0, 5.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {
                "POSITION": delta_accessor(
                    [
                        (1.0, 0.0, 0.0),
                        (float("nan"), float("inf"), float("-inf")),
                        (0.0, 0.0, 2.0),
                    ]
                )
            }
        ],
        weights=[1.0],
    )

    normal_only_mesh = add_morph_mesh(
        "Morph normal only",
        [(-4.0, 0.0, 0.0), (-3.0, 0.0, 0.0), (-4.0, 1.0, 0.0)],
        normals=[(1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)],
        uvs=triangle_uvs,
        targets=[{"NORMAL": delta_accessor([(0.0, 2.0, 0.0), (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)])}],
        weights=[1.0],
    )

    tangent_only_mesh = add_morph_mesh(
        "Morph tangent only",
        [(-5.0, 0.0, -3.0), (-4.0, 0.0, -3.0), (-5.0, 1.0, -3.0)],
        normals=[(0.0, 1.0, 0.0)] * 3,
        uvs=triangle_uvs,
        tangents=triangle_tangents,
        targets=[
            {"TANGENT": delta_accessor([(0.0, 3.0, 0.0), (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)])}
        ],
        weights=[1.0],
    )

    # A mesh whose two primitives split the mesh weight vector 1 + 2.
    split_a = add_morph_mesh(
        "Morph split first",
        [(0.0, -4.0, 0.0), (1.0, -4.0, 0.0), (0.0, -3.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {"POSITION": delta_accessor([(0.0, 0.0, 1.0), (0.0, 0.0, 2.0), (0.0, 0.0, 3.0)])}
        ],
        weights=None,
    )
    split_b = add_morph_mesh(
        "Morph split second",
        [(2.0, -4.0, 0.0), (3.0, -4.0, 0.0), (2.0, -3.0, 0.0)],
        normals=[(0.0, 0.0, 1.0)] * 3,
        uvs=triangle_uvs,
        targets=[
            {"POSITION": delta_accessor([(1.0, 0.0, 0.0)] * 3)},
            {"POSITION": delta_accessor([(0.0, 1.0, 0.0)] * 3)},
        ],
        weights=None,
    )
    builder.meshes[split_a]["primitives"].append(builder.meshes[split_b]["primitives"][0])
    del builder.meshes[split_b]
    builder.meshes[split_a]["weights"] = [0.5, 0.25, 1.0]
    split_mesh = split_a

    skin_triangle_mesh = add_morph_mesh(
        "Morph skinned",
        triangle,
        normals=triangle_normals,
        uvs=triangle_uvs,
        targets=[{"POSITION": delta_accessor([(0.0, 1.0, 0.0), (0.0, 2.0, 0.0), (0.0, 3.0, 0.0)])}],
        weights=[1.0],
        joint_sets=[[(0, 0, 0, 0), (0, 1, 0, 0), (1, 0, 0, 0)]],
        weight_sets=[[(255, 0, 0, 0), (128, 127, 0, 0), (255, 0, 0, 0)]],
    )

    static_mesh = builder.add_mesh(
        "Static triangle",
        [(0.0, 4.0, 4.0), (1.0, 4.0, 4.0), (0.0, 5.0, 4.0)],
        [(0.0, 0.0, 1.0)] * 3,
        triangle_uvs,
        [0, 1, 2],
        material,
    )

    full_node = builder.add_node("Morph full node", mesh=full_mesh)
    shared_node = builder.add_node("Morph shared node", mesh=full_mesh, translation=(0.0, 0.0, 8.0))
    position_node = builder.add_node("Position only node", mesh=position_mesh)
    normal_node = builder.add_node("Position normal node", mesh=normal_mesh)
    matrix_node = builder.add_node(
        "Matrix morph node",
        mesh=normal_mesh,
        matrix=[
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 6.0, 0.0, 1.0,
        ],
    )
    capped_node = builder.add_node("Capped node", mesh=capped_mesh)
    bad_position_node = builder.add_node("Bad position node", mesh=bad_position_mesh)
    bad_normal_node = builder.add_node("Bad normal node", mesh=bad_normal_mesh)
    absolute_node = builder.add_node("Absolute target node", mesh=absolute_mesh)
    unknown_node = builder.add_node("Unknown attribute node", mesh=unknown_mesh)
    nonfinite_node = builder.add_node("Non-finite node", mesh=nonfinite_mesh)
    normal_only_node = builder.add_node("Normal only node", mesh=normal_only_mesh)
    tangent_only_node = builder.add_node("Tangent only node", mesh=tangent_only_mesh)
    duplicate_node = builder.add_node("Duplicate node", mesh=duplicate_mesh, translation=(0.0, 3.0, 0.0))
    split_node = builder.add_node("Split primitive node", mesh=split_mesh)
    static_node = builder.add_node("Static node", mesh=static_mesh)

    identity = [
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    ]
    arm0 = builder.add_node("Morph arm 0")
    arm1 = builder.add_node("Morph arm 1")
    builder.nodes[arm0]["children"] = [arm1]
    skin = builder.add_skin([arm0, arm1], [identity, identity])
    skin_node = builder.add_node("Skin morph node", mesh=skin_triangle_mesh, skin=skin)

    builder.add_animation(
        "weights_linear",
        [
            {
                "node": full_node,
                "path": "weights",
                "times": [0.0, 1.0],
                "values": [0.0, 0.0, 1.0, 0.5],
                "weight_targets": 2,
            },
        ],
    )
    builder.add_animation(
        "weights_step",
        [
            {
                "node": position_node,
                "path": "weights",
                "times": [0.0, 1.0, 2.0],
                "values": [0.2, 0.8, 0.4],
                "interpolation": "STEP",
            },
        ],
    )
    builder.add_animation(
        "weights_cubic",
        [
            {
                "node": normal_node,
                "path": "weights",
                "times": [0.0, 2.0],
                "values": [0.0, 0.0, 3.0, 0.0, 1.0, 0.0],
                "interpolation": "CUBICSPLINE",
            },
        ],
    )
    builder.add_animation(
        "weights_matrix",
        [
            {
                "node": matrix_node,
                "path": "weights",
                "times": [0.0, 1.0],
                "values": [0.0, 1.0],
            },
        ],
    )
    builder.add_animation(
        "weights_capped",
        [
            {
                "node": capped_node,
                "path": "weights",
                "times": [0.0, 1.0],
                "values": [0.0] * 17 + [float(index) / 10.0 for index in range(17)],
                "weight_targets": 17,
            },
        ],
    )
    builder.add_animation(
        "weights_mixed",
        [
            {
                # Two weights per key are required for this node; the channel
                # is skipped and must not extend the clip duration.
                "node": full_node,
                "path": "weights",
                "times": [0.0, 100.0],
                "values": [0.0, 1.0],
            },
            {
                "node": position_node,
                "path": "weights",
                "times": [0.0, 1.0],
                "values": [0.0, 0.25],
            },
        ],
    )
    builder.add_animation(
        "weights_without_morph",
        [
            {
                "node": static_node,
                "path": "weights",
                "times": [0.0, 1.0],
                "values": [0.0, 1.0],
            },
        ],
    )

    document = builder.document(
        [
            full_node,
            shared_node,
            position_node,
            normal_node,
            matrix_node,
            capped_node,
            bad_position_node,
            bad_normal_node,
            absolute_node,
            unknown_node,
            nonfinite_node,
            normal_only_node,
            tangent_only_node,
            duplicate_node,
            split_node,
            arm0,
            skin_node,
            static_node,
        ],
        "mr test asset generator",
    )
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "morph_sampling.glb")


def build_animation_sampling() -> None:
    """Controlled sampling fixture: known STEP/LINEAR/CUBICSPLINE values, a
    shortest-path rotation, a parent/child hierarchy and channels that must be
    skipped without extending the clip duration."""
    builder = GltfBuilder()
    material = builder.add_material(
        {
            "name": "Default",
            "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.8},
        }
    )
    positions, normals, uvs, indices = box(0.3)
    mesh = builder.add_mesh("Cube", positions, normals, uvs, indices, material)

    root = builder.add_node(
        "Root", mesh=mesh, translation=(1.0, 2.0, 3.0), children=[]
    )
    child = builder.add_node(
        "Child", mesh=mesh, translation=(0.0, 1.0, 0.0), scale=(2.0, 2.0, 2.0)
    )
    builder.nodes[root]["children"] = [child]
    step_node = builder.add_node("Step node", mesh=mesh)
    cubic_node = builder.add_node("Cubic node", mesh=mesh)
    matrix_node = builder.add_node(
        "Matrix node",
        mesh=mesh,
        matrix=[
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 4.0, 1.0,
        ],
    )
    orphan = builder.add_node("Orphan", mesh=mesh, translation=(9.0, 9.0, 9.0))

    turn = math.radians(200.0) * 0.5
    builder.add_animation(
        "sampling",
        [
            {
                "node": root,
                "path": "translation",
                "times": [0.0, 1.0],
                "values": [(1.0, 2.0, 3.0), (5.0, 4.0, 3.0)],
            },
            {
                "node": child,
                "path": "rotation",
                "times": [0.0, 1.0],
                "values": [(0.0, 0.0, 0.0, 1.0), (0.0, 2.0 * math.sin(turn), 0.0, 2.0 * math.cos(turn))],
            },
            {
                "node": child,
                "path": "scale",
                "times": [0.0, 2.0],
                "values": [(2.0, 2.0, 2.0), (1.0, 1.0, 1.0)],
            },
            {
                "node": step_node,
                "path": "translation",
                "times": [0.0, 1.0, 2.0],
                "values": [(0.0, 0.0, 0.0), (3.0, 0.0, 0.0), (0.0, 0.0, 0.0)],
                "interpolation": "STEP",
            },
            {
                "node": cubic_node,
                "path": "translation",
                "times": [0.0, 1.0],
                "values": [
                    (0.0, 0.0, 0.0),
                    (0.0, 0.0, 0.0),
                    (6.0, 0.0, 0.0),
                    (-6.0, 0.0, 0.0),
                    (2.0, 0.0, 0.0),
                    (0.0, 0.0, 0.0),
                ],
                "interpolation": "CUBICSPLINE",
            },
            {
                "node": matrix_node,
                "path": "translation",
                "times": [0.0, 100.0],
                "values": [(4.0, 4.0, 4.0), (4.0, 4.0, 4.0)],
            },
            {
                "node": root,
                "path": "translation",
                "times": [0.0, 100.0],
                "values": [(9.0, 9.0, 9.0), (9.0, 9.0, 9.0)],
            },
            {
                "node": root,
                "path": "weights",
                "times": [0.0, 100.0],
                "values": [0.0, 1.0],
            },
            {
                "node": root,
                "path": "custom",
                "times": [0.0, 100.0],
                "values": [0.0, 1.0],
            },
            {
                "node": orphan,
                "path": "translation",
                "times": [0.0, 100.0],
                "values": [(9.0, 9.0, 9.0), (9.0, 9.0, 9.0)],
            },
        ],
    )
    builder.add_animation(
        "static",
        [
            {
                "node": step_node,
                "path": "scale",
                "times": [0.0, 1.0],
                "values": [(1.0, 1.0, 1.0), (1.0, 1.0, 1.0)],
                "interpolation": "STEP",
            },
        ],
    )

    document = builder.document(
        [root, step_node, cubic_node, matrix_node], "mr animation fixtures"
    )
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "animation_sampling.glb")


def build_lights_cluster_showcase() -> None:
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Matte ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.31, 0.33, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.92,
            },
        }
    )
    sphere = builder.add_material(
        {
            "name": "Neutral sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.8, 0.82, 1.0],
                "metallicFactor": 0.05,
                "roughnessFactor": 0.35,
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

    ground_positions, ground_normals, _, ground_indices = ground_plane(5.0, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.62, segments=32, rings=16
    )
    sphere_mesh = builder.add_mesh(
        "Sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, sphere
    )
    block_positions, block_normals, block_uvs, block_indices = box(0.45)
    block_mesh = builder.add_mesh(
        "Block", block_positions, block_normals, block_uvs, block_indices, block
    )

    roots: list[int] = [builder.add_node("Ground node", mesh=ground_mesh)]
    for index, x in enumerate((-3.2, -1.6, 0.0, 1.6, 3.2)):
        roots.append(
            builder.add_node(f"Sphere {index}", mesh=sphere_mesh, translation=(x, 0.62, 0.0))
        )
    roots.append(builder.add_node("Shadow block", mesh=block_mesh, translation=(0.0, 0.45, -2.0)))

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.96, 0.9], "intensity": 1.4}
    ]
    instances: list[tuple[int, int, tuple[float, float, float] | None, tuple[float, float, float] | None]] = [
        (0, sun_node, None, (0.4, -1.0, 0.35))
    ]

    global_specs = (
        ("Global warm point", "point", (-3.4, 2.0, 3.4), (1.0, 0.62, 0.3), 14.0, None),
        ("Global cool point", "point", (3.4, 2.0, 3.4), (0.32, 0.55, 1.0), 14.0, None),
        ("Global green point", "point", (-3.4, 2.0, -3.4), (0.35, 1.0, 0.55), 14.0, None),
        ("Global pink point", "point", (3.4, 2.0, -3.4), (1.0, 0.35, 0.7), 14.0, None),
        ("Global spot 0", "spot", (-2.4, 4.2, 2.4), (1.0, 0.9, 0.75), 60.0, (0.0, 0.0, 0.0)),
        ("Global spot 1", "spot", (2.4, 4.2, 2.4), (0.9, 0.95, 1.0), 60.0, (0.0, 0.0, 0.0)),
        ("Global spot 2", "spot", (-2.4, 4.2, -2.4), (1.0, 0.85, 0.7), 60.0, (0.0, 0.0, 0.0)),
        ("Global spot 3", "spot", (2.4, 4.2, -2.4), (0.8, 0.9, 1.0), 60.0, (0.0, 0.0, 0.0)),
    )
    for name, light_type, position, color, intensity, target in global_specs:
        node = builder.add_node(f"{name} node")
        roots.append(node)
        definition = {
            "name": name,
            "type": light_type,
            "color": list(color),
            "intensity": intensity,
        }
        direction = None
        if light_type == "spot":
            definition["spot"] = {"innerConeAngle": 0.32, "outerConeAngle": 0.55}
            direction = tuple(target[i] - position[i] for i in range(3))
        definitions.append(definition)
        instances.append((len(definitions) - 1, node, position, direction))

    palette = (
        (1.0, 0.55, 0.22),
        (0.32, 0.55, 1.0),
        (0.35, 1.0, 0.55),
        (1.0, 0.35, 0.7),
    )
    grid = 16
    for row in range(grid):
        for column in range(grid):
            x = -3.6 + column * 0.48
            z = -3.6 + row * 0.48
            color = palette[(row * grid + column) % len(palette)]
            name = f"Cluster point {row:02d}-{column:02d}"
            node = builder.add_node(f"{name} node")
            roots.append(node)
            definitions.append(
                {
                    "name": name,
                    "type": "point",
                    "color": list(color),
                    "intensity": 2.5,
                    "range": 2.2,
                }
            )
            instances.append((len(definitions) - 1, node, (x, 1.5, z), None))

    add_punctual_lights(builder, definitions, instances)
    document = builder.document(roots, "mr lights cluster showcase")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), MODEL_DIR / "lights_cluster_showcase.glb")


def build_lights_cluster_300() -> None:
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Matte ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.31, 0.33, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.92,
            },
        }
    )
    sphere = builder.add_material(
        {
            "name": "Neutral sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.78, 0.78, 0.8, 1.0],
                "metallicFactor": 0.05,
                "roughnessFactor": 0.4,
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(5.0, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.5, segments=24, rings=12
    )
    sphere_mesh = builder.add_mesh(
        "Sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, sphere
    )

    roots: list[int] = [builder.add_node("Ground node", mesh=ground_mesh)]
    for index, x in enumerate((-1.5, 0.0, 1.5)):
        roots.append(
            builder.add_node(f"Sphere {index}", mesh=sphere_mesh, translation=(x, 0.5, 0.0))
        )

    definitions = []
    instances = []
    palette = (
        (1.0, 0.6, 0.3),
        (0.4, 0.6, 1.0),
        (0.45, 1.0, 0.6),
    )
    for row in range(15):
        for column in range(20):
            x = -3.8 + column * 0.4
            z = -2.8 + row * 0.4
            color = palette[(row * 20 + column) % len(palette)]
            name = f"Cluster point {row:02d}-{column:02d}"
            node = builder.add_node(f"{name} node")
            roots.append(node)
            definitions.append(
                {
                    "name": name,
                    "type": "point",
                    "color": list(color),
                    "intensity": 2.0,
                    "range": 2.0,
                }
            )
            instances.append((len(definitions) - 1, node, (x, 1.4, z), None))

    add_punctual_lights(builder, definitions, instances)
    document = builder.document(roots, "mr lights cluster 300 fixture")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "lights_cluster_300.glb")


def build_lights_cluster_8() -> None:
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Matte ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.3, 0.31, 0.33, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.92,
            },
        }
    )
    sphere = builder.add_material(
        {
            "name": "Neutral sphere",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.8, 0.8, 0.82, 1.0],
                "metallicFactor": 0.05,
                "roughnessFactor": 0.35,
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

    ground_positions, ground_normals, _, ground_indices = ground_plane(6.0, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.6, segments=32, rings=16
    )
    sphere_mesh = builder.add_mesh(
        "Sphere", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, sphere
    )
    block_positions, block_normals, block_uvs, block_indices = box(0.45)
    block_mesh = builder.add_mesh(
        "Block", block_positions, block_normals, block_uvs, block_indices, block
    )

    roots: list[int] = [builder.add_node("Ground node", mesh=ground_mesh)]
    for index, x in enumerate((-1.8, 0.0, 1.8)):
        roots.append(
            builder.add_node(f"Sphere {index}", mesh=sphere_mesh, translation=(x, 0.6, 0.0))
        )
    roots.append(builder.add_node("Shadow block", mesh=block_mesh, translation=(0.0, 0.45, -2.0)))

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.96, 0.9], "intensity": 1.4}
    ]
    instances = [(0, sun_node, None, (0.4, -1.0, 0.35))]

    global_lights = (
        ("Global warm point", "point", (-2.4, 0.9, 0.8), (1.0, 0.62, 0.3), 70.0, None),
        ("Global cool point", "point", (2.4, 0.9, 0.6), (0.32, 0.55, 1.0), 70.0, None),
        ("Global spot 0", "spot", (0.0, 3.6, 1.2), (1.0, 0.94, 0.82), 180.0, (0.0, 0.0, 0.0)),
        ("Global spot 1", "spot", (0.0, 3.6, -1.8), (0.9, 0.95, 1.0), 180.0, (0.0, 0.0, 0.0)),
    )
    for name, light_type, position, color, intensity, target in global_lights:
        node = builder.add_node(f"{name} node")
        roots.append(node)
        definition = {
            "name": name,
            "type": light_type,
            "color": list(color),
            "intensity": intensity,
        }
        direction = None
        if light_type == "spot":
            definition["spot"] = {"innerConeAngle": 0.3, "outerConeAngle": 0.55}
            direction = tuple(target[i] - position[i] for i in range(3))
        definitions.append(definition)
        instances.append((len(definitions) - 1, node, position, direction))

    finite_lights = (
        ("Finite point 0", (-3.0, 0.5, 0.0), (1.0, 0.6, 0.25), 3.0, 3.0),
        ("Finite point 1", (3.0, 0.5, 0.0), (0.35, 0.6, 1.0), 3.0, 3.0),
        ("Finite point 2", (0.0, 0.5, 2.0), (0.4, 1.0, 0.6), 3.0, 3.0),
    )
    for name, position, color, intensity, light_range in finite_lights:
        node = builder.add_node(f"{name} node")
        roots.append(node)
        definitions.append(
            {
                "name": name,
                "type": "point",
                "color": list(color),
                "intensity": intensity,
                "range": light_range,
            }
        )
        instances.append((len(definitions) - 1, node, position, None))

    add_punctual_lights(builder, definitions, instances)
    document = builder.document(roots, "mr lights cluster 8 fixture")
    document["extensionsUsed"] = ["KHR_lights_punctual"]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "lights_cluster_8.glb")


def build_lights_transmission() -> None:
    builder = GltfBuilder()

    ground = builder.add_material(
        {
            "name": "Ground",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.28, 0.3, 0.33, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.9,
            },
        }
    )
    backdrop = builder.add_material(
        {
            "name": "Backdrop",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.16, 0.24, 0.38, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.8,
            },
        }
    )
    red_block = builder.add_material(
        {
            "name": "Red block",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.75, 0.18, 0.14, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.5,
            },
        }
    )
    clear_glass = builder.add_material(
        {
            "name": "Clear glass",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.92, 0.96, 0.97, 1.0],
                "metallicFactor": 0.0,
                "roughnessFactor": 0.06,
            },
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 1.0},
                "KHR_materials_ior": {"ior": 1.5},
                "KHR_materials_volume": {
                    "thicknessFactor": 0.8,
                    "attenuationColor": [0.9, 0.95, 1.0],
                    "attenuationDistance": 3.0,
                },
            },
        }
    )

    ground_positions, ground_normals, _, ground_indices = ground_plane(5.0, 2.0)
    ground_mesh = builder.add_mesh(
        "Ground", ground_positions, ground_normals, None, ground_indices, ground
    )
    wall_positions, wall_normals, wall_uvs, wall_indices = vertical_quad(3.0, 3.0)
    wall_mesh = builder.add_mesh(
        "Backdrop", wall_positions, wall_normals, wall_uvs, wall_indices, backdrop
    )
    block_positions, block_normals, block_uvs, block_indices = box(0.35)
    red_mesh = builder.add_mesh(
        "Red block", block_positions, block_normals, block_uvs, block_indices, red_block
    )
    sphere_positions, sphere_normals, sphere_uvs, sphere_indices = uv_sphere(
        0.7, segments=40, rings=20
    )
    glass_mesh = builder.add_mesh(
        "Clear glass", sphere_positions, sphere_normals, sphere_uvs, sphere_indices, clear_glass
    )

    roots: list[int] = [builder.add_node("Ground node", mesh=ground_mesh)]
    roots.append(builder.add_node("Backdrop node", mesh=wall_mesh, translation=(0.0, 0.0, -2.3)))
    roots.append(
        builder.add_node("Red block node", mesh=red_mesh, translation=(-0.45, 0.35, -1.15))
    )
    roots.append(builder.add_node("Clear glass node", mesh=glass_mesh, translation=(0.0, 0.8, 0.0)))

    sun_node = builder.add_node("Sun node")
    roots.append(sun_node)
    definitions = [
        {"name": "Key sun", "type": "directional", "color": [1.0, 0.97, 0.92], "intensity": 1.6}
    ]
    instances = [(0, sun_node, None, (0.4, -1.0, 0.3))]

    point_lights = (
        ("Warm point", (-2.4, 1.8, 1.2), (1.0, 0.6, 0.28), 30.0, 6.0),
        ("Cool point", (2.4, 1.8, 1.0), (0.35, 0.6, 1.0), 30.0, 6.0),
        ("Green point", (-1.8, 0.8, -1.4), (0.4, 1.0, 0.6), 20.0, 6.0),
        ("Pink point", (1.8, 0.8, -1.2), (1.0, 0.4, 0.7), 20.0, 6.0),
    )
    for name, position, color, intensity, light_range in point_lights:
        node = builder.add_node(f"{name} node")
        roots.append(node)
        definitions.append(
            {
                "name": name,
                "type": "point",
                "color": list(color),
                "intensity": intensity,
                "range": light_range,
            }
        )
        instances.append((len(definitions) - 1, node, position, None))

    add_punctual_lights(builder, definitions, instances)
    document = builder.document(roots, "mr lights transmission fixture")
    document["extensionsUsed"] = [
        "KHR_lights_punctual",
        "KHR_materials_transmission",
        "KHR_materials_volume",
        "KHR_materials_ior",
    ]
    document["extensionsRequired"] = [
        "KHR_materials_transmission",
        "KHR_materials_volume",
    ]
    document["extensions"] = builder.document_extensions
    write_glb(document, bytes(builder.binary), FIXTURE_DIR / "lights_transmission.glb")


def main() -> None:
    MODELS = MODEL_DIR
    MODELS.mkdir(parents=True, exist_ok=True)
    build_pbr_showcase()
    build_instance_showcase()
    build_transparency_showcase()
    build_lights_showcase()
    build_lights_cluster_showcase()
    build_animation_showcase()
    build_skinning_showcase()
    build_morph_showcase()
    build_light_probe()
    build_benchmark_showcase()
    build_lod_showcase()
    build_lod_invalid_fixture()
    build_oit_layers_stress()
    build_load_stress()
    build_material_extensions_showcase()
    build_material_shading_showcase()
    build_material_layers_showcase()
    build_material_transmission_showcase()
    build_material_diffuse_transmission_showcase()
    build_uv_transform_equivalence()
    build_quantized_showcase()
    build_material_variants_showcase()
    build_material_extension_fixtures()
    build_material_shading_extension_fixtures()
    build_material_layers_extension_fixtures()
    build_material_transmission_extension_fixtures()
    build_material_diffuse_transmission_extension_fixtures()
    build_minimal_cube()
    build_external_asset()
    build_fixtures()
    build_quantized_fixtures()
    build_material_variant_fixtures()
    build_lights_cluster_300()
    build_lights_cluster_8()
    build_lights_transmission()
    build_animation_sampling()
    build_skinning_sampling()
    build_morph_sampling()
    print(f"Generated glTF assets under {MODEL_DIR} and {FIXTURE_DIR}")


if __name__ == "__main__":
    main()
