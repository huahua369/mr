#!/usr/bin/env python3
"""Cross-check docs/third-party-licenses.md against what is actually installed.

Every claim the document makes about the dependency closure is re-derived here
from the four sources of truth listed in the document itself, so an expired
statement fails the gate instead of shipping:

  * the port table against ``tools/collect_licenses.py --table``;
  * the layer-1 (in ``mr.exe``) set against the ninja link line;
  * the LICENSES/ census against ``tools/collect_licenses.py --check``;
  * the asset table against the files on disk;
  * the prose counts (ports, license files, asset bytes, DLLs, NOTICEs).

Run from the repository root: ``python tools/check_licenses.py``.
"""

import io
import os
import re
import subprocess
import sys

DOC = "docs/third-party-licenses.md"
RE = re

failures = []


def fail(msg):
    failures.append(msg)
    print("FAIL %s" % msg)


def ok(msg):
    print("ok   %s" % msg)


def read(path):
    with io.open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def section(text, heading):
    start = text.index(heading)
    nxt = text.find("\n## ", start + 1)
    return text[start:nxt if nxt != -1 else len(text)]


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8")


# --------------------------------------------------------------------------
# 1. the port table against the installed closure
# --------------------------------------------------------------------------
def check_ports(doc):
    result = run(["python", "tools/collect_licenses.py", "--table"])
    if result.returncode != 0:
        fail("collect_licenses.py --table exited %d: %s" % (result.returncode, result.stderr.strip()))
        return {}
    truth = {}
    for line in result.stdout.splitlines():
        cells = [c.strip().strip("`") for c in line.strip().strip("|").split("|")]
        truth[cells[0]] = tuple(cells[1:5])

    rows = {}
    for line in section(doc, "## 1. ").splitlines():
        m = RE.match(r"\| `([^`]+)` \| `([^`]+)` \| (\S+) \| `([^`]+)` \| ([\u2460\u2461\u2462\u2463]+) \| (.*?) \| (.*?) \| `([^`]+)` \|$", line)
        if m:
            rows[m.group(1)] = m.groups()[1:]
    if set(rows) != set(truth):
        fail("port set differs: doc-only=%s installed-only=%s"
             % (sorted(set(rows) - set(truth)), sorted(set(truth) - set(rows))))
    for port, expected in sorted(truth.items()):
        if port not in rows:
            continue
        triplet, version, license_expression, homepage = expected
        got = rows[port]
        if (got[0], got[1], got[2]) != (triplet, version, license_expression):
            fail("port %s: doc=(%s, %s, %s) installed=(%s, %s, %s)"
                 % (port, got[0], got[1], got[2], triplet, version, license_expression))
        declared_home = got[5]
        if homepage and homepage != "(none)" and homepage not in declared_home:
            fail("port %s: homepage differs (%s vs %s)" % (port, declared_home, homepage))
    ok("port table: %d ports match triplet/version/SPDX" % len(truth))
    return rows


# --------------------------------------------------------------------------
# 2. what actually links into mr.exe
# --------------------------------------------------------------------------
LIB_TO_PORT = {
    "SDL3-static.lib": "sdl3",
    "glm.lib": "glm",
    "ktx.lib": "ktx",
    "zstd.lib": "zstd",
    "draco.lib": "draco",
    "astcenc-avx2-static.lib": "ktx",
}


def check_link_closure(doc, rows):
    ninja = "out/build/x64-release/build.ninja"
    if not os.path.isfile(ninja):
        fail("ninja file missing: %s (build Release first)" % ninja)
        return
    line = ""
    for candidate in read(ninja).splitlines():
        if candidate.startswith("build bin\\mr.exe:") or candidate.startswith("build bin/mr.exe:"):
            line = candidate
            break
    if not line:
        fail("no bin/mr.exe link statement in %s" % ninja)
        return
    libs = sorted({os.path.basename(part).split("$")[0] for part in line.split()
                   if part.lower().endswith(".lib") and "mr_core" not in part.lower()})
    unknown = [lib for lib in libs if lib not in LIB_TO_PORT]
    if unknown:
        fail("mr.exe links undeclared libraries: %s" % unknown)
        return
    linked_ports = {LIB_TO_PORT[lib] for lib in libs}
    layer1 = {port for port, cells in rows.items() if "\u2460" in cells[3]}
    header_only = {port for port, cells in rows.items() if "\u2460" in cells[3] and "\u5934\u6587\u4ef6" in cells[4]}
    if linked_ports | header_only != layer1:
        fail("layer-1 set differs: linked+header-only=%s doc=%s"
             % (sorted(linked_ports | header_only), sorted(layer1)))
    else:
        ok("layer 1: %d libraries -> %s (+%s header-only)"
           % (len(libs), sorted(linked_ports), sorted(header_only)))


# --------------------------------------------------------------------------
# 3. LICENSES/ census
# --------------------------------------------------------------------------
def check_licenses(doc):
    result = run(["python", "tools/collect_licenses.py", "--check"])
    census = [line for line in result.stdout.splitlines() if "  LICENSES/" in line]
    if result.returncode != 0:
        fail("collect_licenses.py --check exited %d: %s" % (result.returncode, result.stderr.strip()))
        return None
    block = RE.search(r"```\n((?:[0-9a-f]{64}  LICENSES/\S+\n?)+)", doc)
    if not block:
        fail("LICENSES census block not found in %s" % DOC)
        return
    listed = [line.strip() for line in block.group(1).splitlines() if line.strip()]
    if sorted(listed) != sorted(line.strip() for line in census):
        missing = set(census) - set(listed)
        extra = set(listed) - set(census)
        fail("LICENSES census differs: doc-only=%s source-only=%s"
             % (sorted(extra)[:5], sorted(missing)[:5]))
        return None
    total = sum(os.path.getsize(os.path.join("LICENSES", *entry.split()[1].split("/")[1:]))
                for entry in listed)
    ok("LICENSES census: %d files pinned, %d bytes on disk, byte-identical to the installed copyright"
       % (len(listed), total))
    return len(listed), total


# --------------------------------------------------------------------------
# 4. the asset table against the files on disk
# --------------------------------------------------------------------------
def check_assets(doc):
    rows = {}
    for line in section(doc, "## 5. ").splitlines():
        m = RE.match(r"\| `([^`]+)` \| (\d+) \| (.*?) \| (.*?) \|$", line)
        if m:
            rows[m.group(1)] = int(m.group(2))
    disk = ["tests/outside.png"]
    for root in ("assets", "tests/fixtures"):
        for dirpath, _, names in os.walk(root):
            for name in names:
                disk.append(os.path.join(dirpath, name).replace("\\", "/"))
    if set(rows) != set(disk):
        fail("asset set differs: doc-only=%s disk-only=%s"
             % (sorted(set(rows) - set(disk))[:5], sorted(set(disk) - set(rows))[:5]))
        return
    for path, size in sorted(rows.items()):
        actual = os.path.getsize(path.replace("/", os.sep))
        if actual != size:
            fail("asset %s: doc says %d bytes, disk has %d" % (path, size, actual))
    total = sum(os.path.getsize(p.replace("/", os.sep)) for p in disk)
    ok("asset table: %d files, %d bytes, all present with matching size" % (len(disk), total))
    return total, len(disk)


# --------------------------------------------------------------------------
# 5. prose counts
# --------------------------------------------------------------------------
def check_prose(doc, rows, license_files, license_bytes, asset_total, asset_count):
    claims = [
        ("%d \u4e2a\u7aef\u53e3" % len(rows), "port count"),
        ("%d \u4efd\u6587\u4ef6\u3001%s \u5b57\u8282" % (license_files, format(license_bytes, ",")), "license census size"),
        ("\u5171 %d \u4efd\u3001%s \u5b57\u8282" % (asset_count, format(asset_total, ",")), "asset census size"),
    ]
    for needle, label in claims:
        if needle not in doc:
            fail("prose claim expired (%s): expected to find '%s'" % (label, needle))
    ok("prose: %d ports, %d license files (%s B), %d asset files (%s B)"
       % (len(rows), license_files, format(license_bytes, ","), asset_count, format(asset_total, ",")))
    binaries = [n for n in os.listdir("out/build/x64-release/bin") if n.lower().endswith(".dll")]
    if binaries:
        fail("bin/ now ships DLLs: %s -- the zero-DLL claim in section 2 is expired" % binaries)
    else:
        ok("prose: 0 DLLs next to mr.exe")
    notices = [os.path.join(root, name) for root, _, names in os.walk("out/vcpkg_installed")
               for name in names if name.upper().startswith("NOTICE")]
    if notices:
        fail("installed tree now carries NOTICE files: %s -- section 3 says zero" % notices[:5])
    else:
        ok("prose: 0 NOTICE files in the installed tree")


def main():
    if not os.path.isfile(DOC):
        print("FAIL %s missing" % DOC)
        return 1
    doc = read(DOC)
    rows = check_ports(doc)
    check_link_closure(doc, rows)
    census = check_licenses(doc)
    assets = check_assets(doc)
    if rows and census and assets:
        check_prose(doc, rows, census[0], census[1], assets[0], assets[1])
    print("m4-06 license census check: %d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
