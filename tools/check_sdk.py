#!/usr/bin/env python3
"""M15-00: check the C ABI SDK artifact against the tree's frozen shape.

The SDK is the second release artifact: bin/mr.dll + lib/mr.lib + bin/SDL3.dll
+ lib/SDL3.lib + three public headers + api-manifest.txt + the current shader
products + the same license texts + README. It is deliberately separate from the
frozen run package, so this checker pins its own counts instead of touching
check_docs' M4-04 FROZEN table.

Checks:
  * exact file set / counts (237 = 1 dll + 1 lib + 1 SDL3.dll + 1 SDL3.lib +
    8 static archives + 3 headers + 75 SDL3 headers + 1 manifest + 114 shaders
    + 30 licenses + 1 declaration + 1 README), no extras;
  * headers and README byte-equal to the tree; version header says ABI 0 / 0.1.0;
  * api-manifest.txt equals MR_CAPI_SYMBOLS in CMakeLists.txt;
  * the DLL exports the manifest names and imports exactly one SDL module,
    SDL3.dll (delegated to tools/check_capi.py, which parses the PE itself);
  * the SDK table in docs/release-notes.md matches the zip when --require-docs.

Usage: python tools/check_sdk.py [--zip PATH] [--require-docs]
"""

import argparse
import hashlib
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CMAKE = ROOT / "CMakeLists.txt"
HEADER = ROOT / "include" / "mr" / "mr.h"
INTEROP = ROOT / "include" / "mr" / "mr_interop.h"
SDK_README = ROOT / "docs" / "sdk-readme.md"
NOTES = ROOT / "docs" / "release-notes.md"
DEFAULT_ZIP = ROOT / "out" / "dist" / "mr-0.1.0-windows-x64-sdk.zip"
TOP = "mr-0.1.0-windows-x64-sdk/"

problems = []


def fail(message):
    problems.append(message)
    print("FAIL " + message)


def ok(message):
    print("ok   " + message)


def symbols():
    text = CMAKE.read_text(encoding="utf-8")
    block = text.split("set(MR_CAPI_SYMBOLS", 1)[1].split(")\n", 1)[0]
    return [line.strip() for line in block.splitlines() if line.strip()]


def sdk_table(text):
    found = None
    for chunk in re.split(r"^## ", text, flags=re.M):
        if chunk.startswith("C ABI SDK"):
            found = chunk
            break
    if not found:
        return {}
    rows = {}
    for line in found.splitlines():
        if not line.startswith("|") or "---" in line:
            continue
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if len(cells) >= 2:
            rows[cells[0].strip("`").strip()] = cells[1]
    return rows


def plain(cell):
    return cell.replace("`", "").strip()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--zip", default=str(DEFAULT_ZIP))
    parser.add_argument("--require-docs", action="store_true")
    args = parser.parse_args()

    zip_path = Path(args.zip)
    if not zip_path.is_file():
        print("sdk: missing %s" % zip_path)
        return 1

    names = []
    with zipfile.ZipFile(zip_path) as archive:
        names = [name for name in archive.namelist() if not name.endswith("/")]
        payload = {name: archive.read(name) for name in names}

    wanted = symbols()
    internals = [n for n in names if not n.startswith(TOP)]
    if internals:
        fail("entries outside the top directory: %s" % internals[:4])
    relative = sorted(n[len(TOP):] for n in names if n.startswith(TOP))

    def count(predicate):
        return sum(1 for name in relative if predicate(name))

    dxil = count(lambda n: n.endswith(".dxil"))
    spv = count(lambda n: n.endswith(".spv"))
    counts = {
        "dll": count(lambda n: n == "bin/mr.dll"),
        "lib": count(lambda n: n == "lib/mr.lib"),
        "sdl_dll": count(lambda n: n == "bin/SDL3.dll"),
        "sdl_lib": count(lambda n: n == "lib/SDL3.lib"),
        "static_lib": count(lambda n: n.startswith("lib/static/") and n.endswith(".lib")),
        "header": count(lambda n: n.startswith("include/mr/") and n.endswith(".h")),
        "sdl_header": count(lambda n: n.startswith("include/SDL3/")),
        "manifest": count(lambda n: n == "api-manifest.txt"),
        "shader": dxil + spv,
        "license": count(lambda n: n.startswith("LICENSES/")),
        "declaration": count(lambda n: n == "third-party-licenses.md"),
        "readme": count(lambda n: n == "README.md"),
    }
    expected = {"dll": 1, "lib": 1, "sdl_dll": 1, "sdl_lib": 1, "static_lib": 8,
                "header": 3, "sdl_header": 75, "manifest": 1, "shader": 114,
                "license": 30, "declaration": 1, "readme": 1}
    if len(relative) != 237:
        fail("sdk has %d files, expected 237" % len(relative))
    for key, value in expected.items():
        if counts[key] != value:
            fail("sdk %s count %d != %d" % (key, counts[key], value))
    if dxil != 57 or spv != 57:
        fail("sdk shaders %d .dxil + %d .spv != 57 + 57" % (dxil, spv))
    static_set = {name.rsplit("/", 1)[-1] for name in relative if name.startswith("lib/static/")}
    wanted_static = {"mr_static.lib", "mr_core.lib", "SDL3-static.lib", "glm.lib",
                     "ktx.lib", "zstd.lib", "astcenc-avx2-static.lib", "draco.lib"}
    if static_set != wanted_static:
        fail("sdk static archives %s != %s" % (sorted(static_set), sorted(wanted_static)))
    if "include/SDL3/SDL.h" not in relative:
        fail("sdk is missing include/SDL3/SDL.h")
    for forbidden in ("mr.exe", ".pdb", "assets/"):
        if any(forbidden in name for name in relative):
            fail("sdk carries a forbidden entry: %s" % forbidden)
    if not problems:
        ok("files: 237 = 1 dll + 1 lib + 1 SDL3.dll + 1 SDL3.lib + "
           "8 static archives + 3 public headers + 75 SDL3 headers + 1 manifest + "
           "114 shaders + 30 licenses + 1 declaration + 1 README")

    for name, source in (("include/mr/mr.h", HEADER),
                         ("include/mr/mr_interop.h", INTEROP),
                         ("README.md", SDK_README)):
        shipped = payload.get(TOP + name)
        if shipped is None:
            fail("missing %s" % name)
        elif shipped != source.read_bytes():
            fail("%s differs from %s" % (name, source.relative_to(ROOT)))
    version = payload.get(TOP + "include/mr/mr_version.h", b"").decode("utf-8", "replace")
    if "MR_ABI_VERSION 0" not in version or 'MR_VERSION_STRING "0.1.0"' not in version:
        fail("mr_version.h does not declare ABI 0 / 0.1.0")
    if not problems:
        ok("headers and README byte-equal to the tree; version header is ABI 0 / 0.1.0")

    manifest_text = payload.get(TOP + "api-manifest.txt", b"").decode("utf-8", "replace")
    manifest = [line.strip() for line in manifest_text.splitlines() if line.strip()]
    if manifest != wanted:
        fail("api-manifest.txt (%d names) != MR_CAPI_SYMBOLS (%d names)" % (len(manifest), len(wanted)))
    else:
        ok("api-manifest.txt equals the %d MR_CAPI_SYMBOLS names" % len(wanted))

    with tempfile.TemporaryDirectory() as temp:
        temp_path = Path(temp)
        (temp_path / "mr.dll").write_bytes(payload[TOP + "bin/mr.dll"])
        (temp_path / "api-manifest.txt").write_text(manifest_text, encoding="utf-8")
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "check_capi.py"),
             "--manifest", str(temp_path / "api-manifest.txt"),
             "--header", str(HEADER),
             "--dll", str(temp_path / "mr.dll")],
            capture_output=True, text=True)
        print(result.stdout.strip())
        expected = "exported=%d" % len(manifest)
        if result.returncode != 0:
            fail("check_capi rejected the SDK DLL")
        elif (expected not in result.stdout or "missing=0 extra=0" not in result.stdout
              or "sdl-module=1" not in result.stdout or "sdl=0" not in result.stdout):
            fail("SDK DLL census is not %d/%d with one SDL3.dll import" % (
                len(manifest), len(manifest)))
        else:
            ok("SDK DLL exports %d names and imports one SDL3.dll (shared runtime)" % len(manifest))

    facts = {
        "bytes": zip_path.stat().st_size,
        "sha256": hashlib.sha256(zip_path.read_bytes()).hexdigest(),
        "files": len(relative),
        "shaders": counts["shader"],
        "dxil": dxil,
        "spv": spv,
        "exports": len(manifest),
    }
    if args.require_docs:
        rows = sdk_table(NOTES.read_text(encoding="utf-8"))
        checks = {
            "包": zip_path.name,
            "字节": "`{:,}`".format(facts["bytes"]),
            "sha256": "`%s`" % facts["sha256"],
        }
        for key, value in checks.items():
            if key not in rows or plain(rows[key]) != plain(value):
                fail("release-notes SDK '%s' row != %s" % (key, plain(value)))
        file_cell = rows.get("文件", "")
        found = re.match(r"`([0-9]+)`（(.+)）", file_cell.strip())
        if not found:
            fail("release-notes SDK '文件' row is not '<total>（<breakdown>）'")
        else:
            if int(found.group(1)) != facts["files"]:
                fail("release-notes SDK file total %s != %d" % (found.group(1), facts["files"]))
            for pattern, value in ((r"(\d+) dll", 1), (r"(\d+) lib", 1),
                                   (r"(\d+) SDL3\.dll", 1), (r"(\d+) SDL3\.lib", 1),
                                   (r"(\d+) 静态库", 8), (r"(\d+) 头", 78),
                                   (r"(\d+) 清单", 1), (r"(\d+) 着色器", 114),
                                   (r"(\d+) 许可", 30), (r"(\d+) 声明", 1),
                                   (r"(\d+) README", 1)):
                hit = re.search(pattern, found.group(2))
                if not hit or int(hit.group(1)) != value:
                    fail("release-notes SDK breakdown /%s/ != %d" % (pattern, value))
        shader_numbers = [int(v) for v in re.findall(r"`?([0-9]+)`?", rows.get("着色器", ""))]
        if shader_numbers[:3] != [facts["shaders"], facts["dxil"], facts["spv"]]:
            fail("release-notes SDK shader row != %d = %d + %d" % (facts["shaders"], facts["dxil"], facts["spv"]))
        if "导出" not in rows or int(re.match(r"`?([0-9]+)`?", rows["导出"].strip()).group(1)) != facts["exports"]:
            fail("release-notes SDK export row != %d" % facts["exports"])
        if not problems:
            ok("release-notes SDK table matches the zip")

    print("sdk: %s | %d files | %d bytes | sha256 %s | %d exports" % (
        zip_path.name, facts["files"], facts["bytes"], facts["sha256"], facts["exports"]))
    print("sdk check: FAIL" if problems else "sdk check: PASS")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
