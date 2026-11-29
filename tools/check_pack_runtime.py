#!/usr/bin/env python3
"""M20-03: compare package and disk loads and check refusal/cleanup paths.

Uses the interop host (build-tree or SDK-linked) and mr_pack from a Release
build. The generated bundle has a nested scene and an external PNG and BIN.
"""

import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


ROOT = Path(__file__).resolve().parent.parent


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
        if refusal is not None:
            if status != 1 or refusal not in text or capture.exists():
                raise SystemExit(f"{name}: expected {refusal}; see {log}")
        elif (status != 0 or "pack: source 1 installed (1 nodes)" not in text
              or "pack: PASS" not in text or "GPU resource ledger: 0 live" not in text):
            raise SystemExit(f"{name}: source install/removal failed; see {log}")
        return capture

    good = pack("good")
    packed = host("packed", "--pack", good)
    direct = host("direct", "--add-source", bundle / "scene.gltf")
    if packed.read_bytes() != direct.read_bytes():
        raise SystemExit("packed and direct captures differ")
    print("pack gate: source install/removal after unmount; captures are byte-identical")

    corrupt = work / "corrupt.mrpkg"
    data = bytearray(good.read_bytes())
    toc = struct.unpack_from("<Q", data, 0x18)[0]
    last_payload = struct.unpack_from("<Q", data, toc + 2 * 40 + 16)[0]
    data[last_payload] ^= 1
    corrupt.write_bytes(data)
    host("hash", "--pack", corrupt, refusal="entry hash mismatch for nested/pixel.png")

    duplicate = work / "duplicate.mrpkg"
    data = bytearray(good.read_bytes())
    data[toc + 40:toc + 50] = data[toc:toc + 10]  # duplicate name offset/length
    duplicate.write_bytes(data)
    host("duplicate", "--pack", duplicate, refusal="duplicate entry name: nested/scene.gltf")

    unsafe = pack("unsafe", ("--add", f"nested/NUL.txt={bundle / 'model.bin'}"))
    host("name", "--pack", unsafe, refusal="entry cannot be materialized as a file: nested/NUL.txt")
    print("pack gate: corrupt payload, duplicate entry and reserved name refused; no temp residue")
    print("M20-03 pack runtime: PASS")


if __name__ == "__main__":
    main()
