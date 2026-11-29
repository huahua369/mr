#!/usr/bin/env python3
"""Install only the Windows Jolt editor component and create a local ZIP."""

import argparse
import filecmp
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zipfile


EDITOR_EXE = "bin/mr_editor.exe"


def read_manifest(build):
    path = build / "editor-payload.txt"
    if not path.is_file():
        raise ValueError("no editor manifest; configure the Windows x64 Jolt Release candidate")
    expected = {}
    folded = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        name, sep, source = line.partition("\t")
        if (not sep or any(part in ("", ".", "..") for part in name.split("/"))
                or "\\" in name or ":" in name or name.casefold() in folded):
            raise ValueError(f"invalid or duplicate editor manifest path: {name!r}")
        source = Path(source)
        if not source.is_absolute():
            raise ValueError(f"editor manifest must identify an absolute source for {name}")
        expected[name] = source
        folded.add(name.casefold())
    if (EDITOR_EXE not in expected
            or not any(name.startswith("bin/shaders/") for name in expected)
            or not any(name.startswith("etc/fonts/conf.d/") for name in expected)):
        raise ValueError("incomplete editor manifest (requires executable, SPIR-V and Fontconfig rules)")
    return expected


def check_x64_executable(path):
    with path.open("rb") as binary:
        header = binary.read(64)
        if len(header) == 64 and header[:2] == b"MZ":
            binary.seek(struct.unpack_from("<I", header, 60)[0])
            pe = binary.read(26)
            if pe[:6] == b"PE\0\0\x64\x86" and pe[24:26] == b"\x0b\x02":
                return
    raise ValueError(f"expected an x64 PE32+ executable: {path}")


def payload(stage, expected):
    files = set()
    for path in stage.rglob("*"):
        if path.is_symlink():
            raise ValueError(f"symbolic link in editor stage: {path}")
        if path.is_file():
            files.add(path.relative_to(stage).as_posix())
    if len(files) != len({name.casefold() for name in files}):
        raise ValueError("case-insensitive path collision in editor stage")
    missing = expected.keys() - files
    extras = files - expected.keys()
    if missing or extras:
        raise ValueError(f"incomplete or unexpected editor payload: missing={sorted(missing)}, "
                         f"extra={sorted(extras)}")
    for name, source in expected.items():
        if not source.is_file() or not filecmp.cmp(source, stage / name, shallow=False):
            raise ValueError(f"editor staging changed source bytes: {name}")
    check_x64_executable(stage / EDITOR_EXE)
    return sorted(files)


def package(build, output, cmake):
    if os.name != "nt":
        raise ValueError("the editor packager runs on Windows")
    if output.suffix != ".zip" or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", output.stem):
        raise ValueError("output must be a ZIP with an ASCII package name")
    if output.exists() or output.is_symlink():
        raise FileExistsError(f"will not replace {output}")
    read_manifest(build)  # Refuse a non-candidate configuration before starting a build.
    subprocess.run(
        [cmake, "--build", str(build), "--config", "Release", "--target", "mr_editor"],
        check=True,
    )
    expected = read_manifest(build)  # The build may have regenerated the manifest.
    with tempfile.TemporaryDirectory(prefix=".editor-", dir=output.parent) as work:
        stage = Path(work) / "stage"
        subprocess.run(
            [cmake, "--install", str(build), "--config", "Release",
             "--prefix", str(stage), "--component", "editor"],
            check=True,
        )
        files = payload(stage, expected)
        temporary_zip = Path(work) / "candidate.zip"
        with zipfile.ZipFile(temporary_zip, "w") as archive:
            for name in files:
                entry = zipfile.ZipInfo(f"{output.stem}/{name}", date_time=(1980, 1, 1, 0, 0, 0))
                entry.create_system = 3
                entry.external_attr = (0o100755 if name.endswith(".exe") else 0o100644) << 16
                archive.writestr(entry, (stage / name).read_bytes(), zipfile.ZIP_DEFLATED, 9)
        with zipfile.ZipFile(temporary_zip) as archive:
            if archive.testzip() is not None:
                raise ValueError("editor archive CRC check failed")
        # On Windows rename fails if the target already exists. The source is
        # on the same volume, so an interruption cannot leave a partial final ZIP.
        temporary_zip.rename(output)
    print(f"{output} | {len(files)} files | {output.stat().st_size} bytes")
    print(f"SHA-256 {hashlib.sha256(output.read_bytes()).hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path, help="new ZIP in an existing directory")
    parser.add_argument("--cmake", default="cmake", help="CMake executable")
    args = parser.parse_args()
    try:
        output = args.output.parent.resolve() / args.output.name
        package(args.build_dir.resolve(), output, args.cmake)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"editor packaging failed: {error}\n")


if __name__ == "__main__":
    main()
