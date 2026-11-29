#!/usr/bin/env python3
"""M20-03: compare package and disk loads and check refusal/cleanup paths.

Uses the interop host (build-tree or SDK-linked) and mr_pack from a Release
build. The generated bundle has a nested scene and an external PNG and BIN.
"""

import argparse
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zlib


ROOT = Path(__file__).resolve().parent.parent
HOST_PACK = "mr_interop_host: pack: "
INVALID_ARGUMENT = 1  # Frozen MrResult value in the public C ABI.
CAPTURE_SIZE = (640, 360)
HASH_DETAIL = re.compile(r" \(stored [0-9]+, actual [0-9]+\) — the package is corrupt or was tampered with")


def refusal_matches(text, entry, path, reason):
    failures = []
    mounted = []
    for index, line in enumerate(text.splitlines()):
        if line.startswith(HOST_PACK + "mr_pack_") and " failed " in line:
            failures.append((index, line))
        if line.startswith(HOST_PACK + "mounted id "):
            mounted.append(index)
    if len(failures) != 1:
        return False
    index, line = failures[0]
    prefix = f"{HOST_PACK}{entry} failed (result={INVALID_ARGUMENT}): {entry}: "
    if entry == "mr_pack_mount":
        prefix += f"{path}: "
    if not line.startswith(prefix):
        return False
    detail = line[len(prefix):]
    if detail != reason and not (
            reason.startswith("entry hash mismatch for ") and detail.startswith(reason) and
            HASH_DETAIL.fullmatch(detail[len(reason):])):
        return False
    # A source-add refusal must follow a successful mount, whereas the mount
    # refusal arm must never report having mounted the package.
    if entry == "mr_pack_mount":
        return not mounted
    return len(mounted) == 1 and mounted[0] < index


def capture_bytes(path):
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        raise SystemExit(f"{path}: missing BMP file or DIB header")
    file_size, pixel_offset, dib_size, width, height, planes, bpp, compression = (
        struct.unpack_from("<I4xIIiiHHI", data, 2)
    )
    if not (file_size == len(data) and dib_size >= 40 and
            14 + dib_size <= pixel_offset < file_size):
        raise SystemExit(f"{path}: invalid BMP file size or pixel offset")
    if (width, abs(height)) != CAPTURE_SIZE:
        expected_width, expected_height = CAPTURE_SIZE
        raise SystemExit(f"{path}: BMP is {width}×{abs(height)}, "
                         f"expected {expected_width}×{expected_height}")
    if (planes != 1 or bpp not in (24, 32) or
            not (compression == 0 or (compression == 3 and bpp == 32))):
        raise SystemExit(f"{path}: expected an uncompressed RGB(A) capture")
    if compression == 3 and pixel_offset < 14 + max(dib_size, 52):
        raise SystemExit(f"{path}: missing BMP color masks before pixel data")
    row_bytes = ((width * bpp + 31) // 32) * 4
    if pixel_offset + row_bytes * abs(height) > file_size:
        raise SystemExit(f"{path}: truncated BMP pixel data")
    return data


def fixture(directory):
    directory.mkdir()

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    (directory / "pixel.png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(b"\x00\xff\x80\x40")) + chunk(b"IEND", b""))
    (directory / "model.bin").write_bytes(struct.pack(
        "<9f3I", -0.5, 0, 0, 0.5, 0, 0, 0, 1.2, 0, 0, 1, 2))
    scene = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "translation": [0, 1, 0]}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1,
                                     "material": 0}]}],
        "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
        "textures": [{"source": 0}], "images": [{"uri": "pixel.png"}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
             "min": [-0.5, 0, 0], "max": [0.5, 1.2, 0]},
            {"bufferView": 1, "componentType": 5125, "count": 3, "type": "SCALAR"},
        ],
        "bufferViews": [{"buffer": 0, "byteLength": 36},
                        {"buffer": 0, "byteOffset": 36, "byteLength": 12}],
        "buffers": [{"uri": "model.bin", "byteLength": 48}],
    }
    (directory / "scene.gltf").write_text(json.dumps(scene), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", type=Path, required=True)
    parser.add_argument("--packer", type=Path, required=True)
    parser.add_argument("--shader-dir", type=Path)
    parser.add_argument("--work-dir", type=Path, required=True)
    args = parser.parse_args()
    args.work_dir.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=args.work_dir.resolve()))
    print(f"pack gate: logs and captures in {work}", flush=True)
    temp = work / "temp"
    temp.mkdir()
    env = dict(os.environ, TEMP=str(temp), TMP=str(temp), TMPDIR=str(temp))
    bundle = work / "bundle"
    fixture(bundle)
    scene = "nested/scene.gltf"
    entries = ["--add", f"{scene}={bundle / 'scene.gltf'}", "--scene", scene,
               "--add", f"nested/model.bin={bundle / 'model.bin'}",
               "--add", f"nested/pixel.png={bundle / 'pixel.png'}"]

    def pack(name, extra=()):
        path = work / f"{name}.mrpkg"
        subprocess.run([str(args.packer.resolve()), "--out", str(path), *entries, *extra],
                       check=True, timeout=30)
        return path

    def host(name, mode, path, *, refusal=None):
        capture = work / f"{name}.bmp"
        log = work / f"{name}.log"
        command = [str(args.host.resolve()), "--driver", "direct3d12",
                   "--model", str(ROOT / "assets/models/minimal_cube.glb"),
                   mode, str(path), "--capture", str(capture)]
        if args.shader_dir:
            command += ["--shader-dir", str(args.shader_dir.resolve())]
        with log.open("wb") as output:
            status = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT,
                                    env=env, timeout=120).returncode
        text = log.read_text(encoding="utf-8", errors="replace")
        if list(temp.iterdir()):
            raise SystemExit(f"{name}: leaked extracted files; see {log}")
        if "GPU resource ledger: 0 live" not in text:
            raise SystemExit(f"{name}: missing clean GPU ledger; see {log}")
        if refusal is not None:
            entry, reason = refusal
            if status != 1 or not refusal_matches(text, entry, path, reason) or capture.exists():
                raise SystemExit(
                    f"{name}: expected {entry} result={INVALID_ARGUMENT} with {reason}; see {log}"
                )
        elif (status != 0 or "pack: source 1 installed (1 nodes)" not in text
              or "pack: PASS" not in text):
            raise SystemExit(f"{name}: source install/removal failed; see {log}")
        return capture

    good = pack("good")
    packed = host("packed", "--pack", good)
    direct = host("direct", "--add-source", bundle / "scene.gltf")
    if capture_bytes(packed) != capture_bytes(direct):
        raise SystemExit("packed and direct captures differ")
    print("pack gate: source install/removal after unmount; 640×360 BMP captures are byte-identical")

    corrupt = work / "corrupt.mrpkg"
    data = bytearray(good.read_bytes())
    toc = struct.unpack_from("<Q", data, 0x18)[0]
    last_payload = struct.unpack_from("<Q", data, toc + 2 * 40 + 16)[0]
    data[last_payload] ^= 1
    corrupt.write_bytes(data)
    host("hash", "--pack", corrupt,
         refusal=("mr_pack_source_add", "entry hash mismatch for nested/pixel.png"))

    duplicate = work / "duplicate.mrpkg"
    data = bytearray(good.read_bytes())
    data[toc + 40:toc + 50] = data[toc:toc + 10]  # duplicate name offset/length
    duplicate.write_bytes(data)
    host("duplicate", "--pack", duplicate,
         refusal=("mr_pack_mount", "duplicate entry name: nested/scene.gltf"))

    name_in_header = work / "name-in-header.mrpkg"
    data = bytearray(good.read_bytes())
    struct.pack_into("<QH", data, toc, 0, 6)  # "MRPKG1\0" is not in the names block.
    name_in_header.write_bytes(data)
    host("metadata", "--pack", name_in_header,
         refusal=("mr_pack_mount", "entry 0 name out of bounds"))

    invalid_utf8 = work / "invalid-utf8.mrpkg"
    data = bytearray(good.read_bytes())
    name_offset = struct.unpack_from("<Q", data, toc)[0]
    data[name_offset:name_offset + 4] = b"\xf4\x90\x80\x80"  # A codepoint above U+10FFFF.
    invalid_utf8.write_bytes(data)
    host("utf8", "--pack", invalid_utf8,
         refusal=("mr_pack_mount", "entry 0: entry name is not valid UTF-8"))

    unsafe = pack("unsafe", ("--add", f"nested/NUL.txt={bundle / 'model.bin'}"))
    host("name", "--pack", unsafe,
         refusal=("mr_pack_source_add", "entry cannot be materialized as a file: nested/NUL.txt"))
    print("pack gate: duplicate/range/UTF-8 refused at mount, hash/reserved name at source_add"
          f" (result={INVALID_ARGUMENT}); no temp residue")
    print("M20-03 pack runtime: PASS")


if __name__ == "__main__":
    main()
